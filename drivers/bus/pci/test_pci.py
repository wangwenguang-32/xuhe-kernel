"""Interpret actual PCI enumeration/binding C control flow; no port IO/build."""
from pathlib import Path
import re
import sys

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
                'state', 'driver_count', 'device_count', 'controller_claimed'):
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
            if isinstance(t, A.IdentifierType) and t.names == ['PCIAddress']:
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


def main():
    actual = parse(ROOT / 'drivers/bus/pci/driver.c')
    # Slot 0 is absent; include a multifunction ICH9 and a second PCI bus.
    hardware = {
        (0, 2, 0): (0x100e8086, 0x02000001, 0),
        (0, 31, 0): (0x29188086, 0x06010001, 0x80),
        (0, 31, 2): (0x29228086, 0x01060102, 0),
        (1, 5, 0): (0x12341234, 0x01060001, 0),
        (1, 6, 0): (0x99991234, 0x01060101, 0),
    }
    bound = []
    def probe(device):
        device = unwrap(device)
        bound.append(dict(device['address']))
        return 0 if len(bound) == 1 else -18
    def address(ref):
        a = unwrap(ref)
        return a['bus'], a['device'], a['function']
    def read32(ref, offset):
        data = hardware.get(address(ref))
        return 0xffffffff if data is None else data[0 if offset == 0 else 1]
    devices = Objects([{'address': {}, 'driver': 0, 'probe_error': 0} for _ in range(16)])
    state = {'state': 0, 'driver_count': 0, 'device_count': 0,
             'MAX_PCI_DEVICES': 16, 'MAX_PCI_DRIVERS': 4, 'PCI_MAX_BUS': 2,
             'PCI_ANY_ID': 65535, 'devices': devices, 'drivers': Objects([0] * 4)}
    runner = PCIInterpreter(actual, {'PCI_Read32': read32,
        'PCI_Read8': lambda ref, offset: hardware[address(ref)][2],
        'printf': lambda *_: 0}, state)
    ids = Objects([{'vendor_id': 65535, 'device_id': 65535,
                    'class_code': 0x010601, 'class_mask': 0xffffff}])
    driver = {'name': pointer('ahci'), 'ids': ids, 'id_count': 1, 'probe': probe}
    assert runner.call('pci_register_driver', [driver]) == 0
    assert runner.call('pci_register_driver', [driver]) == 0
    assert state['driver_count'] == 1
    assert runner.call('pci_init', []) == 0
    assert state['device_count'] == 5
    assert bound == [{'bus': 0, 'device': 31, 'function': 2},
                     {'bus': 1, 'device': 6, 'function': 0}]
    assert devices[2]['driver'] is driver and devices[2]['probe_error'] == 0
    assert devices[4]['driver'] == 0 and devices[4]['probe_error'] == -18
    assert devices[3]['driver'] == 0
    assert runner.call('pci_init', []) == 0 and len(bound) == 2
    other = dict(driver, name=pointer('other'))
    assert runner.call('pci_register_driver', [other]) == -1
    for vendor, device, expected in [(65535, 65535, 1), (0x8086, 65535, 1),
                                      (0x1234, 65535, 0), (65535, 0x100e, 0)]:
        id = {'vendor_id': vendor, 'device_id': device,
              'class_code': 0x010600, 'class_mask': 0xffff00}
        assert runner.call('matches', [unwrap(Ref(lambda: devices[2], None)), id]) == expected
    legacy = PCIInterpreter(parse(ROOT / 'drivers/bus/pci/pci.c'),
        {'PCI_Read32': read32}, {'PCI_MAX_BUS': 256, 'true': 1, 'false': 0})
    scan = {'nextAddr': {'bus': 0, 'device': 0, 'function': 0}, 'addr': {}}
    assert legacy.call('PCI_ScanDevice', [scan]) == 1
    assert scan['addr'] == {'bus': 0, 'device': 2, 'function': 0}
    hardware[(255, 31, 7)] = (0x11118086, 0, 0)
    scan = {'nextAddr': {'bus': 255, 'device': 31, 'function': 7}, 'addr': {}}
    assert legacy.call('PCI_ScanDevice', [scan]) == 1
    assert scan['addr'] == {'bus': 255, 'device': 31, 'function': 7}
    assert legacy.call('PCI_ScanDevice', [scan]) == 0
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
    low.call('PCI_Read16', [addr, 6])
    assert ports[-1] == ('inw', (0xcfe,))
    low.call('PCI_Read8', [addr, 11])
    assert ports[-1] == ('inb', (0xcff,))
    low.call('PCI_Write16', [addr, 6, 0x1234])
    assert ports[-1] == ('outw', (0xcfe, 0x1234))
    low.call('PCI_Write8', [addr, 11, 0x12])
    assert ports[-1] == ('outb', (0xcff, 0x12))
    ahci_functions = parse(ROOT / 'drivers/storage/ahci/ahci.c')
    calls = []
    ahci_state = {'controller_claimed': 0, 'ahci': {'addr': {}},
                  'AHCI_ERR_NOT_FOUND': -16, 'AHCI_ERR_CONTROLLER_BUSY': -18}
    probe = PCIInterpreter(ahci_functions,
        {'ahci_initialize_controller': lambda: calls.append('init') or 0}, ahci_state)
    device = {'class_code': 1, 'subclass': 6, 'programming_interface': 0,
              'header_type': 0, 'address': {'bus': 0, 'device': 31, 'function': 2}}
    assert probe.call('ahci_probe', [device]) == -16 and not calls
    device['programming_interface'] = 1
    assert probe.call('ahci_probe', [device]) == 0 and calls == ['init']
    second = dict(device, address={'bus': 1, 'device': 0, 'function': 0})
    assert probe.call('ahci_probe', [second]) == -18 and calls == ['init']
    assert ahci_state['ahci']['addr'] == device['address']
    print('AHCI: rejects wrong interface, receives enumerated address, prevents controller overwrite')
    print('Legacy PCI: empty-slot skipping, last BDF and config byte/word lanes passed')
    print('PCI: empty slots, multifunction, second bus, class/ID matching, binding failure and repeat scan passed')


if __name__ == '__main__':
    main()
