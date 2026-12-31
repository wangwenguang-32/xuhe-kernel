"""Interpret APIC/scheduler C control flow with simulated hardware; no build."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'fs/vfs/tests'))
from vfs_runner import DeviceRunner, Pointer, unwrap, clean
from pycparser import c_ast as A, c_parser

FILES = ['include/apic.h', 'arch/apic/apic_internal.h', 'arch/apic/init.c',
         'arch/apic/lapic.c', 'arch/apic/ioapic.c', 'arch/apic/lapic_timer.c']


def load():
    source = ('typedef unsigned int uint32_t; typedef unsigned long long uint64_t; '
              'typedef unsigned short uint16_t; typedef unsigned char uint8_t;')
    source += ''.join(clean((ROOT / p).read_text(encoding='utf-8')) for p in FILES)
    scheduler = (ROOT / 'kernel/sched/scheduler.c').read_text(encoding='utf-8')
    source += scheduler[scheduler.index('void scheduler_tick(void)'):]
    source = re.sub(r'__asm__\s+volatile\(.*?\);', ';', source, flags=re.S)
    tree = c_parser.CParser().parse(source)
    functions = {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}
    values = dict(UINT32_MAX=0xffffffff, SEG_KERNEL_CODE=8, TASK_RUNNING=3)
    for _ in range(4):
        for p in FILES:
            content = re.sub(r'/\*.*?\*/|//[^\n]*', '', (ROOT / p).read_text(encoding='utf-8'), flags=re.S)
            for name, value in re.findall(r'^#define\s+(\w+)[ \t]+([^\n]+)', content, re.M):
                value = re.sub(r'\b(0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]+\b', r'\1', value).replace('/', '//')
                try:
                    values[name] = int(eval(value, {'__builtins__': {}}, values))
                except (NameError, SyntaxError):
                    pass
    return functions, values


class Runner(DeviceRunner):
    def stmt(self, node, env):
        if isinstance(node, A.Decl) and isinstance(node.type, A.ArrayDecl):
            values = [self.expr(v, env) for v in node.init.exprs]
            env[node.name] = Pointer(values, bits=32)
            return
        return super().stmt(node, env)

    def expr(self, node, env):
        if isinstance(node, A.UnaryOp) and node.op == 'sizeof':
            value = self.expr(node.expr, env)
            return len(value.values) * 4 if isinstance(value, Pointer) else 4
        return super().expr(node, env)


def fixture(mode='ok'):
    functions, state = load()
    state.update(apic_state=dict(lapic_address=0, ioapic_address=0,
        ioapic_inputs=0, max_lvt=0, boot_apic_id=0, spurious_irq_vector=0,
        legacy_vector_base=0, routed=Pointer([0] * state['IOAPIC_MAX_INPUTS'], bits=8), ready=0),
        apic_spurious_interrupt=1, current=0)
    control = dict(flags=0x202, events=[], selected=0, mappings=0,
                   msr=0xfee00100, original=0xfee00100)
    lapic = {state['LAPIC_ID']: 0x02000000,
             state['LAPIC_VERSION']: 0 if mode == 'lapic-version' else 0x00060014}
    io = {state['IOAPIC_REG_VER']: 0 if mode == 'io-version' else 0x00170011}
    def save():
        flags = control['flags']; control['flags'] &= ~0x200
        return flags
    def restore(flags):
        control['flags'] = flags
    def map_io(physical, size):
        control['mappings'] += 1
        if mode == 'map' + str(control['mappings']):
            return 0
        assert size == 4096
        return 0xfc000000 if physical == 0xfee00000 else 0xfc001000
    def read(address):
        if address == 0xfc001010:
            assert not control['flags'] & 0x200
            return io.get(control['selected'], 0)
        return lapic.get(address - 0xfc000000, 0)
    def write(value, address):
        if address == 0xfc001000:
            assert not control['flags'] & 0x200
            control['selected'] = value
        elif address == 0xfc001010:
            io[control['selected']] = value
            control['events'].append(('io', control['selected'], value))
        else:
            lapic[address - 0xfc000000] = value
            control['events'].append(('lapic', address - 0xfc000000, value))
    def msr_write(register, value):
        control['msr'] = value
    runner = Runner(functions, dict(local_irq_save=save, local_irq_restore=restore,
        cpu_has_apic=lambda: mode != 'no-cpu',
        apic_read_msr=lambda register: control['msr'], apic_write_msr=msr_write,
        iomap=map_io, iounmap=lambda address: control['events'].append(('unmap', address)),
        readl=read, writel=write, outb=lambda port, value: control['events'].append(('pic', port, value)),
        _set_idt_entry=lambda *args: control['events'].append(('idt', args[0])),
        schedule=lambda: control['events'].append(('schedule',))), state)
    return runner, state, control, lapic, io


def tests():
    for mode in ('no-cpu', 'map1', 'map2', 'io-version', 'lapic-version'):
        runner, state, control, lapic, io = fixture(mode)
        assert runner.call('apic_init_default', []) == -1
        assert not state['apic_state']['ready'] and control['flags'] == 0x202
        assert control['msr'] == control['original']
        unmaps = [e for e in control['events'] if e[0] == 'unmap']
        assert len(unmaps) == (2 if mode in ('io-version', 'lapic-version') else 1 if mode == 'map2' else 0)
        assert not state['apic_state']['lapic_address'] and not state['apic_state']['ioapic_address']
    runner, state, control, lapic, io = fixture()
    for vectors in ((0x20, 0x20), (0xff, 0x10), (0xff, 0xf8), (0x8f, 0x80)):
        assert runner.call('apic_init', list(vectors)) == -1
    assert not control['mappings']
    assert runner.call('apic_init_default', []) == 0 and control['flags'] == 0x202
    assert state['apic_state']['ready'] and state['apic_state']['boot_apic_id'] == 2
    assert state['apic_state']['ioapic_inputs'] == 24
    for irq in range(16):
        assert io[0x10 + irq * 2] == 0x10000 | (0x20 + irq)
        assert io[0x11 + irq * 2] == 2 << 24
    events = list(control['events'])
    assert runner.call('apic_init_default', []) == 0 and events == control['events']
    assert runner.call('apic_init', [0xef, 0x20]) == -1
    assert runner.call('ioapic_unmask_interrupt', [1]) == 0
    assert not io[0x12] & 0x10000
    assert runner.call('ioapic_mask_interrupt', [1]) == 0
    assert runner.call('ioapic_unmask_interrupt', [23]) == -1
    assert runner.call('ioapic_configure_irq', [23, 0x80, 0, 0]) == -1
    assert runner.call('ioapic_configure_irq', [24, 0x30, 0, 0]) == -1
    assert runner.call('ioapic_configure_irq', [23, 0x40, 1, 1]) == 0
    assert io[0x10 + 46] == 0x1a040
    assert runner.call('ioapic_unmask_interrupt', [23]) == 0
    assert runner.call('lapic_mask_interrupt', [0x123]) == -1
    print('APIC: init defaults/idempotence, rollback/MSR restore, routes, masks and vector validation passed')

    assert runner.call('lapic_timer_init_default', []) == 0
    assert lapic[state['LAPIC_TIMER_INIT_CNT']] == 0x10000
    before = list(control['events'])
    assert runner.call('lapic_timer_init_periodic', [0x20, 100, 3]) == -1
    assert before == control['events']
    for divisor in (1, 2, 4, 8, 16, 32, 64, 128):
        assert runner.call('lapic_timer_init_periodic', [0x20, 100, divisor]) == 0
    runner.call('lapic_timer_stop', [])
    assert not lapic[state['LAPIC_TIMER_INIT_CNT']]
    assert lapic[state['LAPIC_LVT_TIMER']] & state['LAPIC_LVT_MASKED']
    for current, slice_after, scheduled in [(0, 0, False),
            (dict(state=2, time_slice=1), 1, False),
            (dict(state=3, time_slice=2), 1, False),
            (dict(state=3, time_slice=1), 0, True),
            (dict(state=3, time_slice=0), 0, True)]:
        state['current'] = current
        control['events'].clear(); control['flags'] = 2
        runner.call('timer_interrupt_handler', [])
        assert control['events'][0] == ('lapic', state['LAPIC_EOI'], 0)
        assert (('schedule',) in control['events']) == scheduled
        if current:
            assert current['time_slice'] == slice_after
        assert control['flags'] == 2
    state['current'] = dict(state=3, time_slice=2)
    control['flags'] = 0x202
    runner.call('scheduler_tick', [])
    assert state['current']['time_slice'] == 1 and control['flags'] == 0x202
    print('Timer/tick: divisor validation, stop, EOI before scheduling, task states and IRQ restoration passed')
    print('Actual C AST checks passed; hardware/context switching simulated, no kernel build performed.')


if __name__ == '__main__':
    tests()
