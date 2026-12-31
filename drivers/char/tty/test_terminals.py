"""Interpret real fixed-TTY/VGA/keyboard C code with simulated hardware."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'drivers/bus/pci'))
from test_pci import PCIInterpreter, Objects, unwrap
from test_rootfs import Pointer, Ref, pointer, text
from test_algorithms import BreakLoop
from pycparser import c_ast as A, c_parser


class Jump(Exception):
    def __init__(self, label):
        self.label = label


class Runner(PCIInterpreter):
    def ref(self, node, env):
        if isinstance(node, A.ID) and node.name in (
                'active_console', 'consoles_ready', 'xpos', 'ypos',
                'keyboard_state', 'extended_scan', 'release_scan'):
            key = node.name
            return Ref(lambda: self.constants[key],
                       lambda v: self.constants.__setitem__(key, v))
        if isinstance(node, A.ID) and node.name not in env and node.name in self.constants:
            key = node.name
            return Ref(lambda: self.constants[key],
                       lambda v: self.constants.__setitem__(key, v))
        return super().ref(node, env)

    def stmt(self, node, env):
        if isinstance(node, A.Goto):
            raise Jump(node.name)
        if isinstance(node, A.Label):
            return self.stmt(node.stmt, env)
        if isinstance(node, A.Compound):
            items, index = node.block_items or [], 0
            while index < len(items):
                try:
                    self.stmt(items[index], env)
                    index += 1
                except Jump as jump:
                    labels = [i for i, child in enumerate(items)
                              if isinstance(child, A.Label) and child.name == jump.label]
                    if not labels:
                        raise
                    index = labels[0]
            return
        if isinstance(node, A.Switch):
            items = []
            def flatten(item):
                if isinstance(item, (A.Case, A.Default)):
                    items.append(('label', item.expr if isinstance(item, A.Case) else None))
                    for child in item.stmts or []:
                        flatten(child)
                else:
                    items.append(('statement', item))
            for child in node.stmt.block_items or []:
                flatten(child)
            value, start, default = self.expr(node.cond, env), None, None
            for index, (kind, item) in enumerate(items):
                if kind != 'label':
                    continue
                if item is None:
                    default = index
                elif self.expr(item, env) == value:
                    start = index
                    break
            start = default if start is None else start
            if start is not None:
                try:
                    for kind, item in items[start + 1:]:
                        if kind == 'statement':
                            self.stmt(item, env)
                except BreakLoop:
                    pass
            return
        return super().stmt(node, env)


def parse(path):
    source = path.read_text(encoding='utf-8')
    constants = {}
    for name, literal in re.findall(r'^#define (\w+) (0x[0-9a-fA-F]+|[0-9]+)\b', source, re.M):
        constants[name] = int(literal, 0)
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    source = re.sub(r'^\s*#.*$', '', source, flags=re.M)
    prefix = 'typedef unsigned int uint32_t; typedef int int32_t; '
    prefix += 'typedef unsigned short uint16_t; typedef unsigned char uint8_t; '
    prefix += 'typedef signed char int8_t; typedef struct tty tty_t; '
    prefix += 'typedef struct attributes termios_t; typedef struct queue tty_queue_t; '
    prefix += 'typedef struct char_device char_device_t; typedef struct ops char_operations_t;'
    tree = c_parser.CParser().parse(prefix + source)
    functions = {n.decl.name: n for n in tree.ext if isinstance(n, A.FuncDef)}
    return functions, constants, tree


def screen_tests():
    actual, _, _ = parse(ROOT / 'drivers/video/vga/vga.c')
    consoles = Objects([{'cells': Pointer([0] * 2000, bits=16), 'parameters': Pointer([0, 0])}
                        for _ in range(6)])
    state = {'consoles': consoles, 'consoles_ready': 0, 'active_console': 0,
             'TTY_COUNT': 6, 'COLUMNS': 80, 'LINES': 25, 'ATTRIBUTE': 7,
             'xpos': 0, 'ypos': 0, 'video': Pointer([0] * 2000, bits=16)}
    def dequeue(queue, out):
        queue = unwrap(queue)
        if not queue['pending']:
            return 1
        out.put(queue['pending'].pop(0))
        return 0
    io = {'local_irq_save': lambda: 0, 'local_irq_restore': lambda _: None,
          'cursor_set_pos': lambda *_: None, 'cursor_enable': lambda: None,
          'dequeue_head': dequeue}
    runner = Runner(actual, io, state)
    runner.call('vga_clear', [])
    assert all(c['cells'][0] == 0x720 for c in consoles.values)
    runner.call('vga_putchar', [ord('A')])
    runner.call('console_putchar', [1, ord('B')])
    assert state['video'][0] == 0x741 and consoles[1]['cells'][0] == 0x742
    assert runner.call('vga_console_switch', [1]) == 0
    assert state['video'][0] == 0x742 and state['xpos'] == 1
    runner.call('vga_putchar', [ord('C')])
    runner.call('vga_console_switch', [0])
    assert state['video'][0] == 0x741 and state['xpos'] == 1
    assert runner.call('vga_console_switch', [6]) == -1
    assert state['active_console'] == 0
    for line in range(26):
        runner.call('console_putchar', [2, ord('A') + line])
        runner.call('console_putchar', [2, 13])
        runner.call('console_putchar', [2, 10])
    assert state['video'][0] == 0x741
    runner.call('vga_console_switch', [2])
    assert state['video'][0] == 0x743 and state['ypos'] == 24
    for c in 'abc\x1b[2J\x1b[Hq':
        runner.call('console_putchar', [3, ord(c)])
    assert consoles[3]['cells'][0] == 0x771 and consoles[3]['x'] == 1
    assert state['active_console'] == 2
    terminal = {'console_index': 4, 'write': {'pending': [ord('Z')]}}
    runner.call('vga_write', [terminal])
    assert consoles[4]['cells'][0] == 0x75a and state['video'][0] == 0x743
    runner.call('vga_console_switch', [4])
    assert state['video'][0] == 0x75a
    runner.call('vga_clear', [])
    assert consoles[4]['cells'][0] == 0x720 and consoles[0]['cells'][0] == 0x741
    print('VGA: independent screens/cursors, background output, switch, scroll, CSI and clear passed')
    return runner, consoles


def device_tests(video, screens):
    actual, _, _ = parse(ROOT / 'drivers/char/tty/tty_char_device.c')
    from test_line_discipline import build_core
    core, _, terminals, _ = build_core(video)
    def terminal():
        return {'dev': {}, 'name': Pointer([0] * 5, bits=8), 'cdev': {'private_data': 0}}
    devices = Objects([terminal() for _ in range(6)])
    alias = terminal()
    registered = []
    def register(device):
        device = unwrap(device)
        if device not in registered:
            registered.append(device)
        return 0
    state = {'TTY_COUNT': 6, 'devices': devices,
             'active_device': alias, 'operations': {}, 'tty_driver': {}, 'CHAR_ERR_NO_DEVICE': -2,
             'CHAR_ERR_UNSUPPORTED': -3, 'CHAR_ERR_AGAIN': -4}
    io = {'local_irq_save': lambda: 0, 'local_irq_restore': lambda _: None,
          'tty_get': lambda i: terminals[i], 'tty_active': lambda: terminals[video.constants['active_console']],
          'char_publish': register,
          'tty_read': lambda tty, buf, count: core.call('tty_read', [unwrap(tty), buf, count]),
          'tty_write': lambda tty, buf, count: core.call('tty_write', [unwrap(tty), buf, count])}
    runner = Runner(actual, io, state)
    assert runner.call('tty_register_device', []) == 0
    assert [text(unwrap(d['owner'])['name']) for d in registered] == ['tty1', 'tty2', 'tty3', 'tty4', 'tty5', 'tty6', 'tty0']
    assert all(unwrap(unwrap(d['owner'])['driver']) is state['tty_driver'] for d in registered)
    assert runner.call('tty_register_device', []) == 0 and len(registered) == 7
    video.call('vga_console_switch', [0])
    assert runner.call('terminal_write', [devices[1]['cdev'], pointer('D'), 1]) == 1
    assert screens[1]['cells'][2] == 0x744 and video.constants['active_console'] == 0
    assert runner.call('terminal_write', [alias['cdev'], pointer('E'), 1]) == 1
    assert screens[0]['cells'][1] == 0x745
    video.call('vga_console_switch', [5])
    assert runner.call('terminal_write', [alias['cdev'], pointer('F'), 1]) == 1
    assert screens[5]['cells'][0] == 0x746
    core.call('tty_handle_char', [terminals[0], ord('a')])
    core.call('tty_handle_char', [terminals[0], 10])
    core.call('tty_handle_char', [terminals[1], ord('b')])
    out = Pointer([0] * 8, bits=8)
    assert runner.call('terminal_read', [devices[1]['cdev'], out, 8]) == -4
    assert runner.call('terminal_read', [devices[0]['cdev'], out, 8]) == 2
    assert out[0] == ord('a') and out[1] == 10
    assert terminals[1]['edit_length'] == 1
    print('TTY devices: six fixed bindings, tty0 routing, independent canonical input and repeat registration passed')


def initialization_tests(video):
    from test_line_discipline import build_core
    runner, state, terminals, _ = build_core(video, initialize=False)
    assert runner.call('tty_get', [0]) == 0
    runner.call('tty_init', [])
    for index in range(6):
        terminal = unwrap(runner.call('tty_get', [index]))
        assert terminal is terminals[index] and terminal['console_index'] == index
        assert terminal['termios']['c_cc'][state['VEOF']] == 4
    assert runner.call('tty_get', [6]) == 0
    assert runner.call('tty_switch', [0]) == 0
    assert unwrap(runner.call('tty_active', [])) is terminals[0]
    runner.call('tty_handle_char', [terminals[0], ord('x')])
    runner.call('tty_init', [])
    assert terminals[0]['edit_length'] == 1
    assert runner.call('tty_switch', [6]) == -1
    print('TTY initialization: six indices, defaults and non-destructive repeat init passed')


def keyboard_tests(video):
    actual, constants, tree = parse(ROOT / 'drivers/input/keyboard/keyboard.c')
    constants.update({'TTY_COUNT': 6, 'keyboard_state': 0, 'extended_scan': 0, 'release_scan': 0})
    constants['IRQ_KEYBOARD'] = 1
    for result in (0, -1):
        events = []
        probe = Runner(actual, {
            'keyboard_send_command': lambda command: events.append(('command', command)),
            'inb': lambda port: 0,
            'ioapic_unmask_interrupt': lambda irq: events.append(('unmask', irq)) or result,
        }, constants)
        assert probe.call('keyboard_probe', [{}]) == result
        assert events == [('command', 0xae), ('unmask', 1)]
    received = []
    runner = Runner(actual, {'tty_switch': lambda i: video.call('vga_console_switch', [i]),
                            'tty_active': lambda: video.constants['active_console'],
                            'tty_handle_char': lambda tty, ch: received.append((tty, ch))}, constants)
    for node in tree.ext:
        if isinstance(node, A.Decl) and node.name in ('scan_code_normal', 'scan_code_shift'):
            values = [runner.expr(c, {}) for c in node.init.exprs]
            constants[node.name] = Pointer(values + [0] * (128 - len(values)), bits=8)
    def send(*codes):
        for code in codes:
            runner.call('keyboard_process_scan_code', [code])
    send(0x38, 0x3c, 0xbc, 0xb8, 0x1e, 0x9e, 0x1c)
    assert received == [(1, ord('a')), (1, 13)]
    send(0x38, 0x40, 0xc0, 0xb8, 0x30)
    assert received[-1] == (5, ord('b'))
    previous = list(received)
    send(0xe0, 0x4b, 0x3b, 0xbb, 0x38, 0x41, 0xc1, 0xb8)
    assert received == previous and video.constants['active_console'] == 5
    start = len(received)
    send(0x1d, 0x2e, 0xae, 0x20, 0xa0, 0x16, 0x96, 0x11, 0x91,
         0x39, 0xb9, 0x9d, 0x0e)
    assert [c for _, c in received[start:]] == [3, 4, 21, 23, 0, 127]
    print('Keyboard: terminal switching, E0 filtering, ASCII Ctrl keys/NUL and DEL backspace passed')


if __name__ == '__main__':
    video, screens = screen_tests()
    device_tests(video, screens)
    keyboard_tests(video)
    initialization_tests(video)
