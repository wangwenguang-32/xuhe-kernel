"""Exercise actual tty_core/tty_queue C functions without a build or hardware."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_terminals import Runner, parse, Pointer, Objects, Ref, unwrap, pointer

ROOT = Path(__file__).resolve().parents[3]


def constants():
    result = {'CHAR_ERR_INVALID': -1, 'CHAR_ERR_UNSUPPORTED': -3,
              'CHAR_ERR_AGAIN': -4}
    for file in ['include/termios.h', 'include/tty.h']:
        source = (ROOT / file).read_text(encoding='utf-8').replace('\\\n', '')
        for name, literal in re.findall(r'^#define\s+(\w+)\s+(0x[0-9a-fA-F]+|[0-9]+)[uUlL]*\b', source, re.M):
            base = 16 if literal.startswith('0x') else 8 if literal.startswith('0') else 10
            result[name] = int(literal, base)
    return result


def build_core(video=None, initialize=True):
    actual, _, _ = parse(ROOT / 'drivers/char/tty/tty_core.c')
    queue_functions, _, _ = parse(ROOT / 'drivers/char/tty/tty_queue.c')
    actual.update(queue_functions)
    state = constants()
    size = state['TTY_QUEUE_SIZE']
    def queue():
        return {'head': 0, 'tail': 0, 'data': 0,
                'buf': Pointer([0] * size, bits=8), 'wait_head': {}}
    terminals = Objects([{'console_index': 0, 'read': queue(), 'write': queue(),
        'termios': {'c_cc': Pointer([0] * state['NCCS'], bits=8)}, 'operation': {},
        'edit': Pointer([0] * size, bits=8), 'echo_width': Pointer([0] * size, bits=8),
        'records': Pointer([0] * size, bits=16), 'edit_length': 0,
        'record_head': 0, 'record_tail': 0, 'output_column': 0, 'output_stopped': 0,
        'literal_next': 0, 'signal_events': 0, 'dropped_input': 0} for _ in range(6)])
    output, columns = [[] for _ in range(6)], [0] * 6
    def drain(terminal):
        terminal = unwrap(terminal)
        if video:
            video.call('vga_write', [terminal])
            return
        index = terminal['console_index']
        result = [0]
        out = Ref(lambda: result[0], lambda v: result.__setitem__(0, v))
        while runner.call('dequeue_head', [Ref(lambda: terminal['write'], None), out]) == 0:
            c = result[0]
            output[index].append(c)
            if c == 13:
                columns[index] = 0
            elif c == 8:
                columns[index] = (columns[index] - 1) % 80
            elif c == 9:
                columns[index] = (columns[index] + 8 - (columns[index] & 7)) % 80
            elif c >= 32 and c != 127:
                columns[index] = (columns[index] + 1) % 80
    def column(terminal):
        terminal = unwrap(terminal)
        if video:
            return video.call('vga_terminal_column', [terminal])
        return columns[terminal['console_index']]
    state.update({'initialized': 0, 'terminals': terminals,
                  'vga_write': drain, 'vga_terminal_column': column})
    stubs = {'vga_terminal_column': column, 'local_irq_save': lambda: 0, 'local_irq_restore': lambda _: None,
             'NEXT': lambda i: (i + 1) % size,
             'PREVIOUS': lambda i: (i + size - 1) % size,
             'NEXT_RECORD': lambda i: (i + 1) % size,
             'INIT_LIST_HEAD': lambda _: None,
             'EMPTY': lambda q: int(unwrap(q)['head'] == unwrap(q)['tail']),
             'vga_console_init': lambda: video.call('vga_console_init', []) if video else None,
             'vga_console_active': lambda: video.constants['active_console'] if video else 0,
             'vga_console_switch': lambda i: video.call('vga_console_switch', [i]) if video else 0}
    runner = Runner(actual, stubs, state)
    if video:
        video.stubs['dequeue_head'] = lambda queue, out: runner.call('dequeue_head', [queue, out])
    if initialize:
        runner.call('tty_init', [])
    return runner, state, terminals, output


def main():
    core, flags, terminals, output = build_core()
    terminal, other = terminals[0], terminals[1]
    def send(value, target=None):
        target = terminal if target is None else target
        for c in value if isinstance(value, bytes) else value.encode():
            core.call('tty_handle_char', [target, c])
    def read(count=1024, target=None):
        target = terminal if target is None else target
        buf = Pointer([0] * count, bits=8)
        result = core.call('tty_read', [target, buf, count])
        return result, bytes(buf.values[:max(result, 0)])
    def write(data, target=None):
        target = terminal if target is None else target
        return core.call('tty_write', [target, Pointer(list(data), bits=8), len(data)])
    def attributes(target=None):
        target = terminal if target is None else target
        return dict(target['termios'], c_cc=Pointer(list(target['termios']['c_cc'].values), bits=8))
    send('abc')
    assert read()[0] == -4
    send(bytes([127])); send('d\r')
    assert read(2) == (2, b'ab')
    assert read() == (2, b'd\n')
    send('saved\nnew'); send(bytes([21])); send('next\n')
    assert read() == (6, b'saved\n')
    assert read() == (5, b'next\n')
    send('one two  '); send(bytes([23])); send('three\n')
    assert read() == (10, b'one three\n')
    send('partial'); send(bytes([4]))
    assert read(3) == (3, b'par')
    assert read() == (4, b'tial')
    send(bytes([4])); send('after\n')
    assert read() == (0, b'')
    assert read() == (6, b'after\n')
    send(bytes([22, 3, 22, 10])); send('x\n')
    assert read() == (4, bytes([3, 10, ord('x'), 10]))
    assert core.call('tty_take_signals', [terminal]) == 0
    send('discard'); send(bytes([3]))
    assert terminal['edit_length'] == 0 and read()[0] == -4
    assert core.call('tty_take_signals', [terminal]) == flags['TTY_SIGNAL_INTERRUPT']
    assert core.call('tty_take_signals', [terminal]) == 0
    send('independent\n', other)
    assert read()[0] == -4 and read(target=other) == (12, b'independent\n')
    print('Canonical: partial lines, erase/kill/word erase, EOF, quoting, signals and isolation passed')

    send(bytes([19]))
    before = len(output[0])
    assert write(b'paused\n') == 7 and len(output[0]) == before
    assert write(b'other', other) == 5 and output[1][-5:] == list(b'other')
    send(bytes([17]))
    assert bytes(output[0][before:]) == b'paused\r\n'
    attrs = attributes(); attrs['c_iflag'] |= flags['IXANY']
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    send(bytes([19])); assert write(b'z') == 1
    send('r'); assert not terminal['output_stopped']
    send('\n'); assert read() == (2, b'r\n')
    send(bytes([19]))
    assert write(b'q' * 1024) == 1023
    assert write(b'x') == -4
    send(bytes([17]))
    assert not terminal['output_stopped']
    print('Output: per-TTY XON/XOFF, IXANY, finite queue backpressure and CRLF passed')

    attrs = attributes(); attrs['c_lflag'] = 0; attrs['c_iflag'] = 0; attrs['c_oflag'] = 0
    assert core.call('tty_set_termios', [terminal, attrs, 1]) == 0
    send(bytes([0, 127, 255, 3]))
    assert read() == (4, bytes([0, 127, 255, 3]))
    assert read()[0] == -4
    attrs['c_cc'][flags['VMIN']] = 0
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    assert read() == (0, b'')
    attrs['c_oflag'] = flags['OPOST'] | flags['OLCUC'] | flags['XTABS']
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    before = len(output[0]); assert write(b'\ra\tb') == 4
    assert bytes(output[0][before:]) == b'\rA' + b' ' * 7 + b'B'
    attrs['c_cc'][flags['VTIME']] = 1
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == -3
    print('Raw/attributes: NUL/high bytes, VMIN=0, output case/tab expansion and unsupported timers passed')

    core, flags, terminals, output = build_core(); terminal = terminals[0]
    attrs = attributes(); attrs['c_lflag'] &= ~flags['ECHO']
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    send('secret'); send(bytes([18]))
    assert not output[0] and terminal['edit_length'] == 6
    raw = attributes(); raw['c_lflag'] &= ~flags['ICANON']
    assert core.call('tty_set_termios', [terminal, raw, 0]) == -4
    assert terminal['termios']['c_lflag'] & flags['ICANON']
    attrs['c_lflag'] |= flags['ECHONL']
    attrs['c_cc'][flags['VEOL']] = ord(';')
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    send(';'); assert read() == (7, b'secret;') and not output[0]
    send('x\n'); assert read() == (2, b'x\n') and bytes(output[0]) == b'\r\n'
    send('pending')
    assert core.call('tty_set_termios', [terminal, raw, 1]) == 0
    assert not terminal['edit_length'] and read()[0] == -4
    assert not terminal['record_head'] and not terminal['record_tail']
    print('Attributes: disabled echo/reprint, ECHONL, VEOL and safe canonical/raw transitions passed')

    core, flags, terminals, output = build_core(); terminal = terminals[0]
    attrs = attributes(); attrs['c_lflag'] |= flags['NOFLSH']
    assert core.call('tty_set_termios', [terminal, attrs, 0]) == 0
    send('saved'); send(bytes([3])); send('!\n')
    assert read() == (7, b'saved!\n')
    assert core.call('tty_take_signals', [terminal]) == flags['TTY_SIGNAL_INTERRUPT']
    send(bytes([19])); assert write(b'discard me') == 10
    send(bytes([15])); assert not core.call('tty_queue_count', [Ref(lambda: terminal['write'], None)])
    assert write(b'hidden') == 6
    before = len(output[0]); send(bytes([17]))
    assert len(output[0]) == before
    send(bytes([15])); assert write(b'visible') == 7
    assert bytes(output[0][-7:]) == b'visible'
    send(bytes([19])); assert write(b'x' * 1022) == 1022
    assert write(b'\n') == -4
    assert core.call('tty_queue_count', [Ref(lambda: terminal['write'], None)]) == 1022
    send(bytes([17]))
    assert write(b'\n') == 1 and bytes(output[0][-2:]) == b'\r\n'
    print('Controls: NOFLSH, discard/resume and atomic CRLF with one free queue slot passed')

    core, flags, terminals, output = build_core(); terminal = terminals[0]
    send('a' * 1023)
    assert terminal['edit_length'] == 1022 and terminal['dropped_input'] == 1
    send('\n')
    assert read() == (1023, b'a' * 1022 + b'\n')
    assert read()[0] == -4
    for _ in range(1050):
        send(bytes([4]))
        assert read() == (0, b'')
    send('q' * 1022 + '\n')
    send('held\n')
    assert terminal['edit_length'] == 4
    assert read() == (1023, b'q' * 1022 + b'\n')
    send('\n'); assert read() == (5, b'held\n')
    for _ in range(1023):
        send(bytes([4]))
    dropped = terminal['dropped_input']; send(bytes([4]))
    assert terminal['dropped_input'] == dropped + 1
    for _ in range(1023):
        assert read() == (0, b'')
    assert read()[0] == -4
    print('Bounds: editable long lines, full byte/record queues and EOF wraparound passed')


if __name__ == '__main__':
    main()
