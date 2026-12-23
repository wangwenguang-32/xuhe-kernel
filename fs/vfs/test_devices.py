"""Interpret real VFS/DEVFS device-open flow; no kernel build or device IO."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'drivers/char/tty'))
from test_terminals import Runner, Pointer, Objects, Ref, unwrap, pointer
from test_rootfs import text
from pycparser import c_ast as A, c_parser

HEADERS = ['include/device_id.h', 'include/vfs.h', 'include/char_device.h',
           'include/block_device.h', 'fs/vfs/vfs_internal.h']
PREFIX = ('typedef unsigned int uint32_t; typedef int int32_t; '
          'typedef unsigned long long uint64_t; typedef unsigned short uint16_t; '
          'typedef unsigned char uint8_t;')


def clean(source):
    source = re.sub(r'#ifdef __cplusplus.*?#endif', '', source, flags=re.S)
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    return re.sub(r'^\s*#.*(?:\\\n.*)*$', '', source, flags=re.M)


def parse(paths):
    source = PREFIX + ''.join(clean((ROOT / p).read_text(encoding='utf-8'))
                              for p in HEADERS + paths)
    tree = c_parser.CParser().parse(source)
    return {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}


def constants():
    values = {}
    for p in HEADERS:
        source = (ROOT / p).read_text(encoding='utf-8')
        for name, literal in re.findall(r'^#define\s+(\w+)\s+(-?(?:0x[0-9a-fA-F]+|[0-9]+))[uUlL]*\b', source, re.M):
            values[name] = int(literal, 0)
    values.update(VFS_INODE_REGULAR=1, VFS_INODE_DIRECTORY=2,
                  VFS_INODE_CHARACTER=3, VFS_INODE_BLOCK=4)
    return values


def inode(**fields):
    value = dict(number=0, size=0, blocks=0, atime=0, mtime=0, ctime=0,
                 mode=0, uid=0, gid=0, type=0, references=0, links=0,
                 operations=0, i_rdev=0, private_data=0, evict=0)
    value.update(fields)
    return value


def file():
    return dict(inode=0, flags=0, position=0, private_data=0, operations=0,
                active=0, references=0, seekable=0)


def ops(**fields):
    value = dict(open=0, read=0, write=0, mkdir=0, sync=0, close=0, root=0,
                 truncate=0)
    value.update(fields)
    return value


class DeviceRunner(Runner):
    def stmt(self, node, env):
        if isinstance(node, A.EmptyStatement):
            return
        return super().stmt(node, env)

    def ref(self, node, env):
        if isinstance(node, A.UnaryOp) and node.op == '*':
            value = self.expr(node.expr, env)
            if isinstance(value, dict):
                def assign(other):
                    value.clear()
                    value.update(other)
                return Ref(lambda: value, assign)
        return super().ref(node, env)

    def expr(self, node, env):
        if (isinstance(node, A.UnaryOp) and node.op == '~' and
                isinstance(node.expr, A.Constant) and 'ull' in node.expr.value.lower()):
            return (~self.expr(node.expr, env)) & ((1 << 64) - 1)
        if isinstance(node, A.CompoundLiteral):
            name = node.type.type.type.names[0]
            return {'vfs_file_t': file, 'vfs_inode_t': inode}[name]()
        if isinstance(node, A.Assignment) and node.op == '=':
            target = self.ref(node.lvalue, env)
            value = unwrap(self.expr(node.rvalue, env))
            if isinstance(node.rvalue, A.CompoundLiteral):
                old = target.get()
                if isinstance(old, dict) and isinstance(value, dict):
                    old.clear()
                    old.update(value)
                    return old
            target.put(value)
            return value
        return super().expr(node, env)

    @staticmethod
    def binary(op, a, b):
        if op in ('==', '!='):
            a, b = unwrap(a), unwrap(b)
            if isinstance(a, dict) or isinstance(b, dict):
                result = a is b
                return int(result if op == '==' else not result)
        return Runner.binary(op, a, b)


def main():
    values = constants()
    events = []
    characters = {
        'tty1': dict(device_id=0x10000, operations={
            'read': lambda device, buf, n: -4,
            'write': lambda device, buf, n: events.append(('char', unwrap(device), n)) or n}),
        'tty2': dict(device_id=0x10001, operations={
            'read': 0,
            'write': lambda device, buf, n: events.append(('char2', unwrap(device), n)) or n}),
    }
    partition = dict(device_id=0x10000, sector_size=512, sectors=8,
                     operations={"registered": True}, parent=object(), start_lba=2048)
    blocks = {'sda2': partition}
    lookups = []
    def find(registry, name):
        events.append(('name', text(name)))
        return registry.get(text(name), 0)
    def lookup(registry, identifier, kind):
        lookups.append((kind, identifier))
        return next((d for d in registry.values() if d['device_id'] == identifier), 0)
    def block_io(device, lba, buf, count):
        events.append(('block', unwrap(device), lba, count))
        return 0
    stubs = {
        'char_device_find': lambda name: find(characters, name),
        'blk_device_find': lambda name: find(blocks, name),
        'char_device_lookup': lambda identifier: lookup(characters, identifier, 'char'),
        'blk_device_lookup': lambda identifier: lookup(blocks, identifier, 'block'),
        'blk_read_device': block_io, 'blk_write_device': block_io,
        'blk_device_count': lambda: len(blocks), 'blk_sync': lambda: 0,
    }
    vfs = DeviceRunner(parse(['fs/vfs/vfs.c', 'fs/vfs/inode.c']),
                       dict(stubs), dict(values, MOUNTS=8, FILES=32, mount_count=0,
                       initialized=0, files=Objects([file() for _ in range(32)]),
                       mounts=Objects([dict(path=Pointer([0] * 128, bits=8), length=0,
                       ops=0, context=0) for _ in range(8)])))
    devfs = DeviceRunner(parse(['fs/devfs/devfs.c']), stubs,
                        dict(values, DEVFS_INODES=64,
                             device_inodes=Objects([inode() for _ in range(64)])))
    directory_ops = dict(lookup=lambda *args: devfs.call('lookup', args))
    devfs.constants.update(directory_operations=directory_ops,
                           root=inode(number=1, type=2, links=1, operations=directory_ops))
    dev_ops = ops(root=lambda context: devfs.call('root_inode', [context]),
                  open=lambda *a: devfs.call('open_device', a),
                  read=lambda *a: devfs.call('read_device', a),
                  write=lambda *a: devfs.call('write_device', a),
                  sync=lambda context: devfs.call('sync_devices', [context]))
    devfs.constants['devfs_operations'] = dev_ops
    assert vfs.call('vfs_mount', [pointer('/dev'), dev_ops, 0]) == 0
    def open_path(path, flags=3):
        result = [0]
        out = Ref(lambda: result[0], lambda value: result.__setitem__(0, value))
        status = vfs.call('vfs_open', [pointer(path), flags, out])
        return status, unwrap(result[0])
    def buffer(size):
        return Pointer([0] * size, bits=8)

    status, first = open_path('/dev/tty1')
    assert status == 0 and first['inode']['i_rdev'] == 0x10000
    assert first['inode']['type'] == 3 and not first['inode']['private_data']
    assert first['private_data'] is characters['tty1'] and not first['seekable']
    assert first['operations'] is dev_ops
    count = len(lookups); names = sum(e[0] == 'name' for e in events)
    assert vfs.call('vfs_write', [first, pointer('hello'), 5]) == 5
    assert events[-1] == ('char', characters['tty1'], 5)
    assert vfs.call('vfs_read', [first, buffer(8), 8]) == values['VFS_ERR_AGAIN']
    assert len(lookups) == count and sum(e[0] == 'name' for e in events) == names
    assert vfs.call('vfs_seek', [first, 0]) == values['VFS_ERR_UNSUPPORTED']
    status, second = open_path('/dev/tty1')
    assert status == 0 and second['inode'] is first['inode']
    shared = first['inode']; assert shared['references'] == 2
    assert vfs.call('vfs_close', [first]) == 0 and shared['references'] == 1
    assert vfs.call('vfs_close', [second]) == 0 and not shared['references']
    assert vfs.call('vfs_read', [first, buffer(1), 1]) == values['VFS_ERR_INVALID']
    print('Character: inode/number binding, cached callbacks, AGAIN, shared inode and close passed')
    # fork retains the same open file description, including offset/state.
    status, inherited = open_path('/dev/tty1')
    assert status == 0 and inherited['references'] == 1
    shared = inherited['inode']
    assert vfs.call('vfs_file_get', [inherited]) == 0
    assert inherited['references'] == 2 and shared['references'] == 1
    assert vfs.call('vfs_close', [inherited]) == 0
    assert inherited['active'] and inherited['references'] == 1
    assert vfs.call('vfs_write', [inherited, pointer('x'), 1]) == 1
    inherited['references'] = 0xffffffff
    assert vfs.call('vfs_file_get', [inherited]) == values['VFS_ERR_INVALID']
    inherited['references'] = 1
    assert vfs.call('vfs_close', [inherited]) == 0
    assert not shared['references'] and not inherited['active']
    assert vfs.call('vfs_file_get', [inherited]) == values['VFS_ERR_INVALID']
    print('fork file lifetime: shared open handle survives first close and releases inode on last close passed')


    status, held = open_path('/dev/tty1')
    assert status == 0
    shared = held['inode']
    status, disk = open_path('/dev/sda2')
    assert status == 0 and disk['inode']['i_rdev'] == 0x10000
    assert disk['inode']['type'] == 4 and disk['inode'] is not shared
    assert disk['private_data'] is partition and disk['seekable']
    assert disk['operations'] is held['operations'] is dev_ops
    assert vfs.call('vfs_seek', [disk, 1024]) == 0
    assert vfs.call('vfs_read', [disk, buffer(512), 512]) == 512
    assert events[-1] == ('block', partition, 2, 1) and disk['position'] == 1536
    assert vfs.call('vfs_write', [disk, buffer(1), 1]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_seek', [disk, 1]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_seek', [disk, 4096]) == 0
    assert vfs.call('vfs_read', [disk, buffer(512), 512]) == 0
    assert vfs.call('vfs_write', [disk, buffer(512), 512]) == values['VFS_ERR_NO_SPACE']
    assert vfs.call('vfs_truncate', [disk, 0]) == values['VFS_ERR_UNSUPPORTED']
    assert vfs.call('vfs_close', [disk]) == 0
    assert vfs.call('vfs_close', [held]) == 0
    print('Block: separate number namespace, partition object, alignment, EOF and bounds passed')

    for path, flags in [('/dev/tty1', 7), ('/dev/tty1', 11),
                        ('/dev/missing', 1), ('/dev/tty1/child', 1)]:
        status, result = open_path(path, flags)
        assert status < 0 and not result
    blocks['tty1'] = partition
    assert open_path('/dev/tty1')[0] == values['VFS_ERR_INVALID']
    del blocks['tty1']
    status, write_only = open_path('/dev/tty2', 2)
    assert status == 0
    assert vfs.call('vfs_read', [write_only, buffer(1), 1]) == values['VFS_ERR_ACCESS']
    assert vfs.call('vfs_close', [write_only]) == 0
    status, no_reader = open_path('/dev/tty2', 1)
    assert status == 0
    assert vfs.call('vfs_read', [no_reader, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
    assert vfs.call('vfs_close', [no_reader]) == 0
    for value, expected in [(-1, -1), (-2, -2), (-3, -5), (-4, -6), (-5, -7), (-6, -3), (-99, -11), (7, 7)]:
        assert devfs.call('character_result', [value]) == expected
    print('Failures: missing/ambiguous nodes, create/truncate, permissions and error translation passed')

    # Other filesystems retain ownership of opening every inode type.
    # VFS must not intercept their device inodes or query registries for them.
    sentinel = object()
    custom_inode = inode(number=99, type=3, i_rdev=0x10001, private_data=sentinel)
    def custom_open(context, path, flags, handle):
        assert context is sentinel and text(path) == '/console'
        events.append(('custom-open', custom_inode['type']))
        return values['VFS_ERR_UNSUPPORTED']
    def unexpected_root(_):
        raise AssertionError('VFS must not traverse the filesystem during open')
    custom_ops = ops(root=unexpected_root, open=custom_open)
    assert vfs.call('vfs_mount', [pointer('/nodes'), custom_ops, sentinel]) == 0
    lookup_count = len(lookups)
    for kind in (3, 4):
        custom_inode['type'] = kind
        assert open_path('/nodes/console')[0] == values['VFS_ERR_UNSUPPORTED']
        assert events[-1] == ('custom-open', kind)
        assert len(lookups) == lookup_count
    assert custom_inode['private_data'] is sentinel
    assert vfs.call('vfs_mount', [pointer('/invalid'), ops(root=unexpected_root), 0]) == values['VFS_ERR_INVALID']

    # DEVFS alone handles resolving device numbers and binding callbacks.
    custom_inode.update(type=3, i_rdev=0x10001)
    custom = file()
    assert devfs.call('devfs_open_inode', [custom_inode, 3, custom]) == 0
    assert custom['private_data'] is characters['tty2']
    assert custom_inode['private_data'] is sentinel
    custom_inode['i_rdev'] = 0x90009
    assert devfs.call('devfs_open_inode', [custom_inode, 3, file()]) == values['VFS_ERR_NOT_FOUND']

    # Non-device inodes still use the filesystem open/read/write callbacks.
    custom_inode.update(type=1, i_rdev=0)
    def regular_open(context, path, flags, handle):
        assert context is sentinel and text(path) == '/console'
        handle = unwrap(handle); handle['inode'] = custom_inode
        handle['seekable'] = 1
        return 0
    custom_ops.update(open=regular_open,
                      read=lambda f, b, n: events.append(('regular', n)) or n)
    status, regular = open_path('/nodes/console', 1)
    assert status == 0 and regular['operations'] is custom_ops
    assert vfs.call('vfs_read', [regular, buffer(4), 4]) == 4
    assert events[-1] == ('regular', 4)
    assert vfs.call('vfs_close', [regular]) == 0
    print('Filesystem routing: DEVFS-only device binding, no VFS type interception and regular files passed')
    # Failed opens must not consume slots; repeated opens share an inode.
    handles = []
    for _ in range(32):
        status, handle = open_path('/dev/tty1')
        assert status == 0
        handles.append(handle)
    assert open_path('/dev/tty1')[0] == values['VFS_ERR_NO_SPACE']
    assert handles[0]['inode']['references'] == 32
    for handle in handles:
        assert vfs.call('vfs_close', [handle]) == 0
    assert not any(f['active'] for f in vfs.constants['files'].values)

    # Device-IO failure must not advance the block handle's position.
    status, disk = open_path('/dev/sda2')
    assert status == 0
    old_read = devfs.stubs['blk_read_device']
    devfs.stubs['blk_read_device'] = lambda *_: -1
    assert vfs.call('vfs_read', [disk, buffer(512), 512]) == values['VFS_ERR_IO']
    assert disk['position'] == 0
    devfs.stubs['blk_read_device'] = old_read
    assert vfs.call('vfs_close', [disk]) == 0

    # Inode-reference overflow after binding must also release the file slot.
    status, held = open_path('/dev/tty1')
    assert status == 0
    saved_inode = held['inode']; saved_inode['references'] = 0xffffffff
    assert open_path('/dev/tty1')[0] == values['VFS_ERR_INVALID']
    assert sum(f['active'] for f in vfs.constants['files'].values) == 1
    saved_inode['references'] = 1
    assert vfs.call('vfs_close', [held]) == 0

    # Exhaust the inode pool without recycling an inode with live references.
    pool = devfs.constants['device_inodes'].values
    for index, node in enumerate(pool):
        node.update(type=3, i_rdev=0x20000 + index, references=1)
    output = [0]
    out = Ref(lambda: output[0], lambda value: output.__setitem__(0, value))
    assert devfs.call('device_inode', [3, 0x80000, 0, out]) == values['VFS_ERR_NO_SPACE']
    pool[17]['references'] = 0
    assert devfs.call('device_inode', [3, 0x80000, 0, out]) == 0
    assert unwrap(output[0]) is pool[17] and pool[0]['i_rdev'] == 0x20000
    print('Lifetime: full file/inode pools, failed-open cleanup and IO-failure positions passed')
    for kind in (values['VFS_INODE_REGULAR'], values['VFS_INODE_DIRECTORY'], 99):
        invalid = file()
        invalid['inode'] = inode(type=kind)
        assert devfs.call('read_device', [invalid, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
        assert devfs.call('write_device', [invalid, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
    print('Unified IO: shared device operation table, type dispatch and unsupported inode rejection passed')
    print('Actual C AST checks passed; no kernel build or disk IO performed.')


if __name__ == '__main__':
    main()
