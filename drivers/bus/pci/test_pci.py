"""Test C enumeration with simulated config space and interpret low-level helpers."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'init'))
from test_rootfs import BootInterpreter, Pointer, Ref, pointer
from pycparser import c_ast as A, c_parser


def unwrap(value):
    return value.get() if isinstance(value, Ref) else value


class Objects(Pointer):
    def __setitem__(self, index, value):
        self.values[self.offset + index] = value


class PCIInterpreter(BootInterpreter):
    def ref(self, node, env):
        if isinstance(node, A.ID) and node.name in (
                'controller_claimed', 'ahci_disk_driver', 'ahci_pci_driver', 'pci_bus_type'):
            key = node.name
            return Ref(lambda: self.constants[key],
                       lambda v: self.constants.__setitem__(key, v))
        if isinstance(node, A.StructRef):
            obj, key = unwrap(self.expr(node.name, env)), node.field.name
            return Ref(lambda: obj[key], lambda v: obj.__setitem__(key, v))
        return super().ref(node, env)

    def stmt(self, node, env):
        if isinstance(node, A.Decl) and isinstance(node.type, A.TypeDecl):
            t = node.type.type
            if isinstance(t, A.IdentifierType) and t.names == ['pci_address']:
                env[node.name] = {'bus': 0, 'device': 0, 'function': 0}
                return
        return super().stmt(node, env)

    def expr(self, node, env):
        if isinstance(node, A.FuncCall) and not isinstance(node.name, A.ID):
            callback = self.expr(node.name, env)
            return callback(*[self.expr(x, env) for x in node.args.exprs])
        if isinstance(node, A.Assignment):
            field = node.lvalue.field.name if isinstance(node.lvalue, A.StructRef) else None
            if field in ('address', 'addr') or (isinstance(node.lvalue, A.ID) and node.lvalue.name == 'current'):
                value = dict(unwrap(self.expr(node.rvalue, env)))
                self.ref(node.lvalue, env).put(value)
                return value
        return super().expr(node, env)


def parse(file):
    def clean(s):
        s = re.sub(r'/\*.*?\*/|//[^\n]*', '', s, flags=re.S)
        s = re.sub(r'^\s*#.*$', '', s, flags=re.M)
        s = re.sub(r'__asm__\s+volatile\(.*?\);', ';', s, flags=re.S)
        return re.sub(r'__attribute__\s*\(\(.*?\)\)', '', s, flags=re.S)
    prefix = 'typedef unsigned int uint32_t; typedef unsigned short uint16_t; '
    prefix += 'typedef unsigned long long uint64_t; '
    prefix += 'typedef unsigned char uint8_t; typedef unsigned char bool; '
    prefix += 'typedef unsigned int uintptr_t; typedef unsigned int dma_addr_t; '
    prefix += 'typedef struct block block_device_t; typedef struct ops block_operations_t;'
    prefix += clean((ROOT / 'include/pci.h').read_text(encoding='utf-8'))
    if file.name == 'ahci.c':
        prefix += clean((ROOT / 'include/ahci.h').read_text(encoding='utf-8'))
    tree = c_parser.CParser().parse(prefix + clean(file.read_text(encoding='utf-8')))
    return {n.decl.name: n for n in tree.ext if isinstance(n, A.FuncDef)}


def check_ahci_registration(functions):
    # An existing PCI device may trigger probe before pci_register_driver returns.
    state = {'pci_bus_type': object(), 'ahci_disk_driver': object(),
             'ahci_pci_driver': object(), 'DEVICE_ERR_INVALID': -1,
             'DEVICE_ERR_NO_SPACE': -6, 'MBR_PARTITION_COUNT': 4}
    registered = set()
    regions = {}

    def reserve(driver, major, first, count):
        owner = unwrap(driver)
        if not room or owner in regions:
            return 0
        regions[owner] = (major, first, count)
        return 1 << 16

    def release(driver):
        del regions[unwrap(driver)]
        return 0

    def register_disk(driver):
        if not space:
            return -6
        registered.add(unwrap(driver))
        return 0

    def register_controller(driver):
        assert unwrap(driver) is state['ahci_pci_driver']
        assert state['ahci_disk_driver'] in registered
        # An immediate probe must be able to publish the disk and four partitions.
        assert regions[state['ahci_disk_driver']] == (0, 0, 5)
        registered.add(unwrap(driver))
        return 0

    registry = PCIInterpreter(functions, {
        'bus_registered': lambda bus: ready and unwrap(bus) is state['pci_bus_type'],
        'driver_registered': lambda drv: unwrap(drv) in registered,
        'blk_device_region_reserve': reserve,
        'blk_device_region_release': release,
        'driver_register': register_disk, 'pci_register_driver': register_controller,
    }, state)
    ready, room, space = False, True, True
    assert registry.call('ahci_register_driver', []) == -1
    assert not registered and not regions
    ready, room = True, False
    assert registry.call('ahci_register_driver', []) == -6
    assert not registered and not regions
    room, space = True, False
    assert registry.call('ahci_register_driver', []) == -6
    assert not registered and not regions
    space = True
    assert registry.call('ahci_register_driver', []) == 0
    assert registry.call('ahci_register_driver', []) == 0
    assert state['ahci_pci_driver'] in registered


def main():
    with tempfile.TemporaryDirectory(prefix='xuhe-pci-') as tmp:
        exe = Path(tmp) / 'test_pci.exe'
        subprocess.run([
            'clang', '-std=gnu99', '-O2', '-Wall', '-Wextra', '-Werror',
            '-fno-builtin-printf', '-I', 'fs/vfs/tests/host', '-I', 'drivers/block',
            '-idirafter', 'include', 'drivers/bus/pci/tests/test_pci.c',
            'drivers/bus/pci/bus.c', 'drivers/bus/pci/driver.c',
            'drivers/bus/pci/scan.c', 'drivers/device_number.c', 'fs/vfs/tests/host/slab.c',
            'drivers/drivers_init.c', 'drivers/bus/platform/platform.c',
            'drivers/bus/usb/usb.c',
            'drivers/char/core/char_registry.c', 'drivers/char/core/char_device.c',
            'drivers/char/mem/memdev.c', 'drivers/char/tty/tty_char_device.c',
            'drivers/core/driver.c', 'drivers/core/device.c',
            'drivers/core/bus.c', 'drivers/core/class.c',
            'drivers/block/blk_device.c', 'drivers/block/blk_registry.c',
            'fs/vfs/tests/host/blk_cache.c', '-o', exe,
        ], cwd=ROOT, check=True)
        for args in ([], ['--scan-first'], ['--boot'], ['--bus-conflict'], ['--driver-full']):
            subprocess.run([exe, *args], timeout=5, check=True)
    # Legacy scanner should skip holes and reach the final BDF exactly once.
    hardware = {(0, 2, 0): (0x100e8086, 0x02000001, 0)}
    def address(ref):
        a = unwrap(ref)
        return a['bus'], a['device'], a['function']
    def read32(ref, offset):
        data = hardware.get(address(ref))
        return 0xffffffff if data is None else data[0 if offset == 0 else 1]
    legacy = PCIInterpreter(parse(ROOT / 'drivers/bus/pci/scan.c'),
        {'pci_read32': read32}, {'PCI_MAX_BUS': 256, 'true': 1, 'false': 0})
    scan = {'nextAddr': {'bus': 0, 'device': 0, 'function': 0}, 'addr': {}}
    assert legacy.call('pci_scan_device', [scan]) == 1
    assert scan['addr'] == {'bus': 0, 'device': 2, 'function': 0}
    hardware[(255, 31, 7)] = (0x11118086, 0, 0)
    scan = {'nextAddr': {'bus': 255, 'device': 31, 'function': 7}, 'addr': {}}
    assert legacy.call('pci_scan_device', [scan]) == 1
    assert scan['addr'] == {'bus': 255, 'device': 31, 'function': 7}
    assert legacy.call('pci_scan_device', [scan]) == 0
    ports = []
    def io(name):
        def operation(*args):
            ports.append((name, args))
            return 0xabcd
        return operation
    low = PCIInterpreter(parse(ROOT / 'drivers/bus/pci/pci.c'),
        {'local_irq_save': lambda: 0x200, 'local_irq_restore': lambda _: None,
         **{name: io(name) for name in ('outl', 'outw', 'outb', 'inl', 'inw', 'inb')}},
        {'PCI_ADDR': 0xcf8, 'PCI_DATA': 0xcfc})
    addr = {'bus': 0, 'device': 31, 'function': 2}
    low.call('pci_read16', [addr, 6])
    assert ports[-1] == ('inw', (0xcfe,))
    low.call('pci_read8', [addr, 11])
    assert ports[-1] == ('inb', (0xcff,))
    low.call('pci_write16', [addr, 6, 0x1234])
    assert ports[-1] == ('outw', (0xcfe, 0x1234))
    low.call('pci_write8', [addr, 11, 0x12])
    assert ports[-1] == ('outb', (0xcff, 0x12))
    ahci_functions = parse(ROOT / 'drivers/storage/ahci/ahci.c')
    check_ahci_registration(ahci_functions)
    calls = []
    ahci_state = {'controller_claimed': 0, 'ahci': {'addr': {}},
                  'AHCI_ERR_NOT_FOUND': -16, 'AHCI_ERR_CONTROLLER_BUSY': -18}
    probe = PCIInterpreter(ahci_functions,
        {'ahci_initialize_controller': lambda: calls.append('init') or 0}, ahci_state)
    ahci_state['ahci_disk'] = {}
    device = {'dev': {}, 'class_code': 1, 'subclass': 6, 'programming_interface': 0,
              'header_type': 0, 'address': {'bus': 0, 'device': 31, 'function': 2}}
    assert probe.call('ahci_probe', [device]) == -16 and not calls
    device['programming_interface'] = 1
    assert probe.call('ahci_probe', [device]) == 0 and calls == ['init']
    second = dict(device, address={'bus': 1, 'device': 0, 'function': 0})
    assert probe.call('ahci_probe', [second]) == -18 and calls == ['init']
    assert ahci_state['ahci']['addr'] == device['address']
    assert unwrap(ahci_state['ahci_disk']['parent']) is device['dev']
    print('AHCI: rejects wrong interface, receives enumerated address, prevents controller overwrite')
    print('Legacy PCI: empty-slot skipping, last BDF and config byte/word lanes passed')
    print('Boot: explicit driver registration, capacity failure and deferred keyboard passed')
    print('PCI: both registration orders, multifunction, ID matching, fallback and disk hierarchy passed')


if __name__ == '__main__':
    main()
