"""Interpret actual PKMAP C code with simulated page refs, IRQs and TLB IO."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'fs/vfs'))
from test_devices import DeviceRunner, Pointer, Objects, Ref, unwrap, clean
from pycparser import c_ast as A, c_parser


SOURCES = ['include/paging.h', 'include/kernel.h', 'include/highmem.h', 'mm/highmem.c']


def definitions():
    values = {}
    for _ in range(12):
        for name in SOURCES:
            source = (ROOT / name).read_text(encoding='utf-8')
            source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
            for key, expression in re.findall(r'^#define\s+(\w+)[ \t]+([^\n]+)', source, re.M):
                expression = re.sub(r'\b(0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]+\b', r'\1', expression).replace('/', '//')
                try:
                    values[key] = int(eval(expression, {'__builtins__': {}}, values)) & 0xffffffff
                except (NameError, SyntaxError, TypeError):
                    pass
    return values


def functions():
    source = 'typedef unsigned int uint32_t; '
    source += ''.join(clean((ROOT / p).read_text(encoding='utf-8')) for p in SOURCES)
    source = re.sub(r'__attribute__\s*\(\(aligned\(\d+\)\)\)', '', source)
    source = re.sub(r'__asm__ volatile\("invlpg.*?;', 'test_invlpg(address);', source, flags=re.S)
    tree = c_parser.CParser().parse(source)
    return {n.decl.name: n for n in tree.ext if isinstance(n, A.FuncDef)}


class Runner(DeviceRunner):
    def stmt(self, node, env):
        if isinstance(node, A.Decl) and isinstance(node.type, A.ArrayDecl):
            env[node.name] = Pointer([0] * self.expr(node.type.dim, env), bits=32)
            return
        return super().stmt(node, env)

    def expr(self, node, env):
        if isinstance(node, A.Assignment) and isinstance(node.lvalue, A.ID) and node.lvalue.name == 'link':
            value = self.expr(node.rvalue, env)
            self.ref(node.lvalue, env).put(value)
            return value
        return super().expr(node, env)


def fixture():
    state = definitions()
    assert state['DIRECT_MAP_SIZE'] == 896 * 1024 * 1024
    assert state['IOREMAP_SIZE'] == 16 * 1024 * 1024
    assert state['PKMAP_SIZE'] == 48 * 1024 * 1024
    assert state['PKMAP_START'] == 0xfd000000 and state['PKMAP_END'] == 0xffffffff
    assert state['PKMAP_TABLES'] == 12 and state['PKMAP_SLOTS'] == 12288
    assert not any(name.startswith('FIXMAP') for name in state)
    state.update(ready=0, free_head=state['NO_SLOT'],
        pkmap_tables=Objects([dict(entries=Pointer([0xdeadbeef] * 1024, bits=32)) for _ in range(state['PKMAP_TABLES'])]),
        mappings=Objects([dict(physical=0, users=0, next=0) for _ in range(state['PKMAP_SLOTS'])]),
        buckets=Pointer([0] * state['PKMAP_HASH_SIZE'], bits=32),
        _pdt=dict(entries=Pointer([0] * 1024, bits=32)))
    control = dict(flags=0x202, direct_ready=True, table_fail=-1, pin_fail=False,
                   refs={}, puts=[], gets=[], invalidations=[], restores=[])
    def save():
        old = control['flags']; control['flags'] &= ~0x200
        return old
    def restore(flags):
        control['flags'] = flags; control['restores'].append(flags)
    def direct_physical(pointer, out):
        value = unwrap(pointer)
        if isinstance(value, dict):
            index = next(i for i, table in enumerate(state['pkmap_tables'].values) if table is value)
            if index == control['table_fail']:
                return -1
            out.put(0x200000 + index * 4096)
            return 0
        if isinstance(value, int) and 0xc0000000 <= value < 0xf8000000:
            out.put(value - 0xc0000000)
            return 0
        return -1
    def get(physical):
        assert not control['flags'] & 0x200
        if control['pin_fail'] or not control['refs'].get(physical):
            return -1
        control['gets'].append(physical)
        control['refs'][physical] += 1
        return 0
    def put(physical):
        assert not control['flags'] & 0x200
        assert control['refs'][physical] > 0
        control['refs'][physical] -= 1
        control['puts'].append(physical)
        return 0
    def invalidate(address):
        assert not control['flags'] & 0x200
        assert state['PKMAP_START'] <= address <= state['PKMAP_END']
        control['invalidations'].append(address)
    runner = Runner(functions(), dict(mm_irq_save=save, mm_irq_restore=restore,
        direct_map_is_ready=lambda: control['direct_ready'],
        direct_map_physical=direct_physical,
        direct_map_pointer=lambda p: 0xc0000000 + p if p < state['DIRECT_MAP_SIZE'] else 0,
        physical_page_refcount=lambda p: control['refs'].get(p, 0),
        physical_page_get=get, physical_page_put=put, test_invlpg=invalidate), state)
    return runner, state, control


def pte(state, address):
    slot = (address - state['PKMAP_START']) // 4096
    return state['pkmap_tables'][slot // 1024]['entries'][slot % 1024]


def init_tests():
    for mode in ('ok', 'occupied-first', 'occupied-last', 'no-direct', 'table-fail', 'no-pgd'):
        runner, state, control = fixture()
        original = state['_pdt']
        first_pde = state['PKMAP_START'] >> 22
        tables = state['PKMAP_TABLES']
        if mode.startswith('occupied'):
            original['entries'][first_pde if mode.endswith('first') else 1023] = 0xabc003
        if mode == 'no-direct':
            control['direct_ready'] = False
        if mode == 'table-fail':
            control['table_fail'] = 2
        if mode == 'no-pgd':
            state['_pdt'] = 0
        before = list(original['entries'].values)
        status = runner.call('highmem_init', [])
        assert control['flags'] == 0x202
        if mode == 'ok':
            assert status == 0 and state['ready']
            assert original['entries'].values[first_pde:] == [0x200003 + i * 4096 for i in range(tables)]
            assert not any(p for t in state['pkmap_tables'].values for p in t['entries'].values)
            assert not control['gets'] and not control['puts']
            snapshot = list(original['entries'].values)
            assert runner.call('highmem_init', []) == 0
            assert snapshot == original['entries'].values
        else:
            assert status == -1 and not state['ready']
            assert before == original['entries'].values
            original['entries'].values[first_pde:] = [0] * tables
            state['_pdt'] = original
            control.update(direct_ready=True, table_fail=-1)
            assert runner.call('highmem_init', []) == 0
    print('PKMAP init: twelve shared tables, validation before publication, no data allocation and retry passed')


def mapping_tests():
    runner, state, control = fixture()
    low, first, second = 0x100000, 0x38000000, 0x38100000
    control['refs'].update({low: 1, first: 1, second: 1})
    assert runner.call('kmap_page', [first]) == 0
    assert runner.call('kmap_page', [low]) == 0xc0100000
    assert runner.call('kunmap_page', [0xc0100000]) == 0
    assert runner.call('highmem_init', []) == 0
    first_addr = runner.call('kmap_page', [first])
    assert first_addr == state['PKMAP_START'] and control['flags'] == 0x202
    assert pte(state, first_addr) == first | 3 and not pte(state, first_addr) & 4
    assert control['refs'][first] == 2
    # Simulated second caller can reuse the global address without another pin.
    assert runner.call('kmap_page', [first]) == first_addr
    assert control['refs'][first] == 2 and state['mappings'][0]['users'] == 2
    second_addr = runner.call('kmap_page', [second])
    assert second_addr == first_addr + 4096
    # Switchable PGDs refer to exactly the same table frames.
    child_pdes = list(state['_pdt']['entries'].values)
    assert child_pdes[state['PKMAP_START'] >> 22:] == [0x200003 + i * 4096 for i in range(state['PKMAP_TABLES'])]
    assert runner.call('kunmap_page', [first_addr]) == 0
    assert pte(state, first_addr) == first | 3
    assert runner.call('kunmap_page', [first_addr]) == 0  # Not reverse order.
    assert pte(state, first_addr) == 0 and control['refs'][first] == 1
    assert runner.call('kunmap_page', [first_addr]) == -1
    assert pte(state, second_addr) == second | 3
    assert runner.call('kunmap_page', [second_addr]) == 0
    assert control['refs'][second] == 1 and control['flags'] == 0x202
    assert control['invalidations'] == [first_addr, second_addr, first_addr, second_addr]
    for bad in (0, first_addr + 1, state['PKMAP_START'] - 4096):
        assert runner.call('kunmap_page', [bad]) == -1
    assert runner.call('kmap_page', [first + 1]) == 0
    assert runner.call('kmap_page', [0x39000000]) == 0
    control['pin_fail'] = True
    assert runner.call('kmap_page', [first]) == 0
    control['pin_fail'] = False
    address = runner.call('kmap_page', [first])
    slot = (address - state['PKMAP_START']) // 4096
    state['mappings'][slot]['users'] = 0xffffffff
    assert runner.call('kmap_page', [first]) == 0
    state['mappings'][slot]['users'] = 1
    # Owner may drop its page reference; the mapping's pin keeps it alive.
    control['refs'][first] -= 1
    assert runner.call('kunmap_page', [address]) == 0 and not control['refs'][first]
    # Calls inside an existing IRQ-disabled section must not enable interrupts.
    control['flags'] = 2
    address = runner.call('kmap_page', [second])
    assert control['flags'] == 2
    assert runner.call('kunmap_page', [address]) == 0 and control['flags'] == 2
    print('Mappings: reuse/refcounts, one page pin, arbitrary unmap order, IRQ state and bad inputs passed')


def exhaustion_tests():
    runner, state, control = fixture()
    assert runner.call('highmem_init', []) == 0
    slots = state['PKMAP_SLOTS']
    pages = [0x38000000 + i * 4096 for i in range(slots + 1)]
    control['refs'].update({page: 1 for page in pages})
    addresses = [runner.call('kmap_page', [page]) for page in pages[:-1]]
    assert addresses == [state['PKMAP_START'] + i * 4096 for i in range(slots)]
    assert addresses[-1] == 0xfffff000
    assert runner.call('kmap_page', [pages[-1]]) == 0
    assert control['refs'][pages[-1]] == 1 and control['flags'] == 0x202
    # Reusing an existing mapping still works when there are no free slots.
    assert runner.call('kmap_page', [pages[0]]) == addresses[0]
    assert runner.call('kunmap_page', [addresses[0]]) == 0
    # Remove a non-head collision-chain entry and reuse exactly its slot.
    freed = 1234
    assert runner.call('kunmap_page', [addresses[freed]]) == 0
    replacement = runner.call('kmap_page', [pages[-1]])
    assert replacement == addresses[freed]
    for index in range(slots - 1, -1, -1):
        if index != freed:
            assert runner.call('kunmap_page', [addresses[index]]) == 0
    assert runner.call('kunmap_page', [replacement]) == 0
    assert all(count == 1 for count in control['refs'].values())
    assert not any(m['users'] for m in state['mappings'].values)
    assert all(b == state['NO_SLOT'] for b in state['buckets'].values)
    assert not any(p for table in state['pkmap_tables'].values for p in table['entries'].values)
    assert len(control['gets']) == len(control['puts']) == slots + 1
    print('Capacity: 12288 slots/all twelve tables, full-pool failure/reuse, hash collisions and complete cleanup passed')


if __name__ == '__main__':
    init_tests()
    mapping_tests()
    exhaustion_tests()
    print('Actual C AST checks passed; IRQ/refcount/TLB backends simulated, no kernel build performed.')
