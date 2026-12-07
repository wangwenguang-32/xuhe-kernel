"""Interpret actual virtual-area C code with simulated slab/page allocation."""
from pathlib import Path
import sys
import re

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'fs/vfs'))
from test_devices import DeviceRunner, Pointer, Ref, unwrap, clean
from test_rootfs import text
from test_highmem import definitions as mapping_definitions
from pycparser import c_ast as A, c_parser


def functions():
    paths = ['include/paging.h', 'include/slab.h', 'mm/virtual_area.h',
             'include/io_mapping.h', 'mm/virtual_area.c', 'mm/vmalloc.c',
             'mm/io_mapping.c']
    source = ('typedef unsigned int uint32_t; typedef unsigned char uint8_t; '
              'typedef unsigned long long uint64_t; ')
    source += ''.join(clean((ROOT / p).read_text(encoding='utf-8')) for p in paths)
    source = re.sub(r'__asm__\s+volatile\(.*?\);', ';', source, flags=re.S)
    tree = c_parser.CParser().parse(source)
    return {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}


class Runner(DeviceRunner):
    def stmt(self, node, env):
        if isinstance(node, A.Decl) and isinstance(node.type, A.ArrayDecl):
            env[node.name] = Pointer([0] * self.expr(node.type.dim, env), bits=32)
            return
        return super().stmt(node, env)

    def expr(self, node, env):
        # Preserve addresses of list links rather than their pointed-to value.
        if (isinstance(node, A.Assignment) and isinstance(node.lvalue, A.ID)
                and node.lvalue.name == 'link'):
            value = self.expr(node.rvalue, env)
            self.ref(node.lvalue, env).put(value)
            return value
        if isinstance(node, A.UnaryOp) and node.op == 'sizeof':
            assert isinstance(node.expr, A.Typename)
            assert node.expr.type.type.name == 'virtual_area'
            return 20  # Actual five 32-bit fields, including next, on i386.
        if isinstance(node, A.Cast):
            value = self.expr(node.expr, env)
            if isinstance(node.to_type.type, A.PtrDecl) and isinstance(value, int):
                return value if value >= 0xf8000000 else self.constants['tables'][value - 0xc0000000]
            return value
        return super().expr(node, env)


def fixture():
    layout = mapping_definitions()
    state = dict(VMALLOC_START=layout['VMALLOC_START'], VMALLOC_END=layout['VMALLOC_END'],
                 IOREMAP_START=layout['IOREMAP_START'], IOREMAP_END=layout['IOREMAP_END'],
                 VAREA_RAM=1, VAREA_IO=2, PAGE_PRESENT=1, PAGE_WRITE=2,
                 GFP_KERNEL=0, KERNEL_VIRT_BASE=0xc0000000,
                 virtual_areas_ready=0, areas=0, virtual_area_cache={}, tables={})
    directory = dict(entries=Pointer([0] * 1024, bits=32))
    state['_pdt'] = directory
    control = dict(page_calls=0, page_fail=0, cache_fail=False, alloc_fail=False,
                   cache_calls=0, alloc_calls=0, free_calls=0, live={}, pages=set())
    def page(flags):
        assert flags == state['GFP_KERNEL']
        control['page_calls'] += 1
        if control['page_calls'] == control['page_fail']:
            return 0
        physical = 0x1000000 + control['page_calls'] * 4096
        state['tables'][physical] = Pointer([0xdeadbeef] * 1024, bits=32)
        control['pages'].add(physical)
        return physical
    def free_page(physical):
        control['pages'].remove(physical)
    def cache_init(cache, name, size, alignment):
        assert unwrap(cache) is state['virtual_area_cache']
        assert text(name) == 'virtual_area' and size == 20 and alignment == 8
        control['cache_calls'] += 1
        if control['cache_fail']:
            return -1
        unwrap(cache)['ready'] = True
        return 0
    def cache_alloc(cache):
        assert unwrap(cache).get('ready')
        control['alloc_calls'] += 1
        if control['alloc_fail']:
            return 0
        # Dirty recycled storage: the C code must initialize every field.
        record = dict(start=99, size=99, offset=99, kind=99, next=99)
        control['live'][id(record)] = record
        return record
    def cache_free(cache, record):
        record = unwrap(record)
        assert unwrap(cache) is state['virtual_area_cache']
        assert control['live'].pop(id(record)) is record
        control['free_calls'] += 1
        record.clear()  # Poison to expose accesses after free.
        return 0
    runner = Runner(functions(), dict(alloc_page=page, free_page=free_page,
        kmem_cache_init=cache_init, kmem_cache_alloc=cache_alloc,
        kmem_cache_free=cache_free), state)
    return runner, state, control, directory


def init_tests():
    for mode in ('normal', 'page-fail', 'cache-fail', 'no-directory'):
        runner, state, control, directory = fixture()
        existing = 0x300000 | 3
        directory['entries'][992] = existing
        if mode == 'page-fail':
            control['page_fail'] = 3
        if mode == 'cache-fail':
            control['cache_fail'] = True
        if mode == 'no-directory':
            state['_pdt'] = 0
        result = runner.call('virtual_area_init', [])
        assert directory['entries'][992] == existing
        if mode == 'normal':
            assert result == 0 and state['virtual_areas_ready']
            assert len(control['pages']) == ((state['IOREMAP_END'] >> 22) + 1 - (state['VMALLOC_START'] >> 22)) - 1 and not control['live']
            assert all(not any(state['tables'][p].values) for p in control['pages'])
            calls = control['cache_calls'], control['page_calls']
            assert runner.call('virtual_area_init', []) == 0
            assert calls == (control['cache_calls'], control['page_calls'])
        else:
            assert result == -1 and not state['virtual_areas_ready']
            assert not control['pages'] and not control['live']
            assert not any(directory['entries'].values[993:(state['IOREMAP_END'] >> 22) + 1])
            control.update(page_fail=0, cache_fail=False)
            state['_pdt'] = directory
            assert runner.call('virtual_area_init', []) == 0
    print('Init: lazy metadata, shared PDE preservation, failures/rollback, retry and repeat init passed')


def area_tests():
    runner, state, control, _ = fixture()
    reserve = lambda size, kind=1: unwrap(runner.call('virtual_area_reserve', [size, kind]))
    release = lambda record: runner.call('virtual_area_release', [record])
    assert reserve(4096) == 0
    assert runner.call('virtual_area_init', []) == 0
    for size, kind in ((0, 1), (1, 1), (4096, 0), (4096, 3), (0x4001000, 1)):
        assert reserve(size, kind) == 0
    assert not control['alloc_calls']
    # More live records than the former static array allowed.
    records = [reserve(4096) for _ in range(300)]
    assert len(control['live']) == 300
    assert [r['start'] for r in records] == [0xf8000000 + i * 4096 for i in range(300)]
    assert all(r['size'] == 4096 and r['kind'] == 1 and not r['offset'] for r in records)
    assert records[-1]['next'] == 0
    release(records[1]); release(records[2])
    joined = reserve(8192)
    assert joined['start'] == 0xf8001000
    # Failed metadata allocation neither consumes a gap nor alters the list.
    release(records[4]); before = state['areas']
    control['alloc_fail'] = True
    assert reserve(4096) == 0 and state['areas'] is before
    control['alloc_fail'] = False
    assert reserve(4096)['start'] == 0xf8004000
    io = reserve(8192, 2); io['offset'] = 123
    assert io['start'] == 0xfc000000 and io['kind'] == 2
    assert unwrap(runner.call('virtual_area_find', [io['start'] + 123, 2])) is io
    assert not runner.call('virtual_area_find', [io['start'], 2])
    assert not runner.call('virtual_area_find', [io['start'] + 123, 1])
    calls = control['free_calls']
    release(0); release(dict(start=0))
    assert calls == control['free_calls']
    while state['areas']:
        release(state['areas'])
    release(io)  # A released pointer is not in the list; do not free twice.
    assert not control['live'] and not state['areas']
    # Address exhaustion must not allocate/leak an unnecessary slab object.
    whole = reserve(0x4000000)
    calls = control['alloc_calls']
    assert reserve(4096) == 0 and calls == control['alloc_calls']
    whole_io = reserve(state['IOREMAP_END'] - state['IOREMAP_START'] + 1, 2)
    calls = control['alloc_calls']
    assert reserve(4096, 2) == 0 and calls == control['alloc_calls']
    release(whole); release(whole_io)
    assert not control['live']
    print('Areas: 300 live records, hole reuse/coalescing, slab failure, IO offsets and release passed')
    print('Bounds: invalid/uninitialized requests and full RAM/IO ranges leak no records passed')


def mapping_tests():
    runner, state, control, _ = fixture()
    assert runner.call('virtual_area_init', []) == 0
    baseline = set(control['pages'])
    maps, failures = {}, dict(calls=0, fail_at=0)
    def map_page(directory, virtual, physical, flags):
        failures['calls'] += 1
        if failures['calls'] == failures['fail_at']:
            return -1
        assert virtual not in maps
        maps[virtual] = physical
        return 0
    def translate(directory, virtual, out):
        if virtual not in maps:
            return -1
        out.put(maps[virtual])
        return 0
    runner.stubs.update(mm_irq_save=lambda: 0, mm_irq_restore=lambda f: None,
        map_virtual_to_physical=map_page, translate_virtual_to_physical=translate,
        unmap_virtual_address=lambda d, v: maps.pop(v))
    address = runner.call('vmalloc', [8192])
    assert address == 0xf8000000 and len(control['live']) == 1
    assert len(control['pages']) == len(baseline) + 2
    runner.call('vfree', [address])
    assert not maps and not control['live'] and control['pages'] == baseline
    for mode in ('page-fail', 'map-fail', 'slab-fail'):
        control['page_fail'] = control['page_calls'] + 2 if mode == 'page-fail' else 0
        control['alloc_fail'] = mode == 'slab-fail'
        failures['fail_at'] = failures['calls'] + 2 if mode == 'map-fail' else 0
        assert runner.call('vmalloc', [8192]) == 0
        assert not maps and not control['live'] and control['pages'] == baseline
    control.update(page_fail=0, alloc_fail=False)
    failures['fail_at'] = 0
    address = runner.call('iomap', [0xfebf0123, 5000])
    assert address == 0xfc000123 and len(maps) == 2
    assert len(control['live']) == 1 and control['pages'] == baseline
    runner.call('iounmap', [address])
    assert not maps and not control['live'] and control['pages'] == baseline
    failures['fail_at'] = failures['calls'] + 2
    assert runner.call('iomap', [0xfebf0123, 5000]) == 0
    assert not maps and not control['live'] and control['pages'] == baseline
    print('Callers: vmalloc/vfree, offset iomap/iounmap and page/map/slab failure cleanup passed')


if __name__ == '__main__':
    init_tests()
    area_tests()
    mapping_tests()
    print('Actual C AST checks passed; slab/page backends simulated, no kernel build performed.')
