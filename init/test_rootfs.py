"""Check actual boot/VFS initialization C control flow without a kernel build.

Uses the Ext2 test interpreter with mocked drivers and mounts. No disk IO.
"""
import ast
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'fs' / 'ext2'))
from test_algorithms import Interpreter, Ref, Pointer
from pycparser import c_ast as A, c_parser


class BootInterpreter(Interpreter):
    def expr(self, node, env):
        if isinstance(node, A.Constant) and node.type == 'string':
            return Pointer(list(ast.literal_eval(node.value).encode()) + [0], bits=8)
        if isinstance(node, A.UnaryOp) and node.op == 'sizeof':
            value = self.expr(node.expr, env)
            return len(value.values) - value.offset
        return super().expr(node, env)

    def stmt(self, node, env):
        if isinstance(node, A.Decl) and isinstance(node.type, A.ArrayDecl):
            env[node.name] = Pointer([0] * self.expr(node.type.dim, env), bits=8)
            return
        return super().stmt(node, env)

    def ref(self, node, env):
        if isinstance(node, A.ID) and node.name in ('ready', 'initialized'):
            key = node.name
            return Ref(lambda: self.constants[key],
                       lambda value: self.constants.__setitem__(key, value))
        return super().ref(node, env)


def functions(path):
    source = path.read_text(encoding='utf-8')
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    source = re.sub(r'^\s*#.*$', '', source, flags=re.M)
    prefix = 'typedef unsigned char uint8_t; typedef unsigned int uint32_t; typedef int int32_t; '
    prefix += 'typedef struct map multiboot_memory_map_t; typedef struct part part_t; '
    prefix += 'typedef unsigned long long uint64_t; typedef unsigned int device_id_t; '
    prefix += 'typedef struct block block_device_t; typedef struct inode vfs_inode_t; '
    prefix += 'typedef struct file vfs_file_t; typedef struct vfs_superblock vfs_superblock_t;'
    tree = c_parser.CParser().parse(prefix + source)
    return {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}


def text(pointer):
    values = []
    for index in range(len(pointer.values) - pointer.offset):
        if not pointer[index]:
            break
        values.append(pointer[index])
    return bytes(values).decode()


def pointer(value):
    return Pointer(list(value.encode()) + [0], bits=8)


def option_tests():
    actual = functions(ROOT / 'arch' / 'boot' / 'multiboot_init.c')
    cases = [('', 0, ''), ('quiet', 0, ''),
             ('root=/dev/sda2', 1, '/dev/sda2'),
             ('quiet\troot=/dev/sda3 rw', 1, '/dev/sda3'),
             ('otherroot=/dev/sda1', 0, ''),
             ('root=', -1, ''), ('root=/dev/sda1 root=/dev/sda2', -1, None),
             ('root=' + 'a' * 128, -1, '')]
    for command, expected, value in cases:
        runner = BootInterpreter(actual, {}, {'command_line': Pointer([0] * 1024, bits=8)})
        source = pointer(command)
        assert runner.call('save_command_line', [source, len(source.values)]) == 0
        out = Pointer([0] * 128, bits=8)
        assert runner.call('boot_get_option', [pointer('root'), out, 128]) == expected
        if value is not None:
            assert text(out) == value
    runner = BootInterpreter(actual, {}, {'command_line': Pointer([0] * 1024, bits=8)})
    assert runner.call('save_command_line', [Pointer([65] * 8, bits=8), 8]) == -1
    assert runner.call('save_command_line', [pointer('a' * 1024), 1025]) == -1
    print('Command line: exact options, whitespace, missing/duplicate/empty/overlong values passed')


def partition_tests():
    actual = functions(ROOT / 'drivers' / 'block' / 'partition' / 'partition.c')
    runner = BootInterpreter(actual, {}, {})
    for disk, index, expected in [('sda', 1, 'sda2'), ('sda', 3, 'sda4'),
                                   ('ahci0', 1, 'ahci0p2'),
                                   ('nvme0n1', 0, 'nvme0n1p1')]:
        name = Pointer([0] * 64, bits=8)
        runner.call('make_partition_name', [name, pointer(disk), len(disk), index])
        assert text(name) == expected
    print('Partition naming: sda2, original MBR slots and digit suffixes passed')


def boot_tests():
    actual = functions(ROOT / 'init' / 'rootfs.c')
    for failure in (None, 'option', 'absent', 'bad-path', 'scan',
                    'missing', 'mount', 'vfs', 'sync'):
        events = []
        scanned = [False]
        disk = {'name': pointer('sda'), 'device_id': 65536, 'parent': 0}
        root = {'name': pointer('sda2'), 'device_id': 65538, 'parent': disk}
        def event(name):
            events.append(name)
            return -11 if name == failure else 0
        def option(name, out, capacity):
            assert text(name) == 'root'
            events.append('option')
            if failure in ('option', 'absent'):
                return -1 if failure == 'option' else 0
            value = 'sda2' if failure == 'bad-path' else '/dev/sda2'
            for index, char in enumerate(value.encode() + bytes([0])):
                out[index] = char
            return 1
        def scan(identifier):
            assert identifier == disk['device_id']
            scanned[0] = True
            return event('scan')
        def find(name):
            assert text(name) == 'sda2'
            return root if scanned[0] and failure not in ('scan', 'missing') else 0
        def mount(path, device):
            assert text(path) == '/' and device == root['device_id']
            return event('mount')
        runner = BootInterpreter(actual, {
            'boot_get_option': option,
            'blk_device_find': find, 'blk_device_count': lambda: 1,
            'blk_device_get': lambda _: disk, 'partition_scan_mbr': scan,
            'ext2_mount': mount, 'vfs_init': lambda: event('vfs'),
            'vfs_sync': lambda: event('sync'), 'printf': lambda *_: 0,
            'device_id_major': lambda n: n >> 16,
            'device_id_minor': lambda n: n & 65535,
        }, {'ready': 0, 'VFS_ERR_NOT_FOUND': -2, 'VFS_ERR_INVALID': -1,
            'VFS_PATH_MAX': 128})
        status = runner.call('rootfs_init', [])
        if failure is None:
            assert status == 0 and events == ['option', 'scan', 'mount', 'vfs', 'sync']
            assert runner.call('rootfs_init', []) == 0 and len(events) == 5
        else:
            assert status < 0 and runner.constants['ready'] == 0
            last = 'option' if failure in ('option', 'absent', 'bad-path') else failure
            assert events[-1] == ('scan' if last == 'missing' else last)
    print('Rootfs: root parameter, device selection, startup failures and repeated init passed')


def vfs_tests():
    actual = functions(ROOT / 'fs' / 'vfs' / 'mount.c')
    for mode in ('no-root', 'bad-root', 'exists', 'missing', 'bad-dev',
                 'lookup-error', 'mkdir-error', 'mount-error'):
        events = []
        def lookup(path, out):
            events.append(('lookup', text(path)))
            if text(path) == '/':
                out.put({'type': 1 if mode == 'bad-root' else 2})
                return 0
            if mode in ('missing', 'mkdir-error'):
                return -2
            if mode == 'lookup-error':
                return -11
            out.put({'type': 1 if mode == 'bad-dev' else 2})
            return 0
        def mkdir(path):
            events.append(('mkdir', text(path)))
            return -11 if mode == 'mkdir-error' else 0
        def mount(path, *_):
            events.append(('mount', text(path)))
            return -11 if mode == 'mount-error' else 0
        runner = BootInterpreter(actual, {
            'vfs_find_mount': lambda _: 0 if mode == 'no-root' else {'length': 1},
            'vfs_lookup_path': lookup, 'vfs_mkdir': mkdir, 'devfs_mount': mount,
        }, {'initialized': 0, 'VFS_ERR_NOT_FOUND': -2,
            'VFS_ERR_NOT_DIRECTORY': -10, 'VFS_INODE_DIRECTORY': 2})
        result = runner.call('vfs_init', [])
        if mode in ('exists', 'missing'):
            assert result == 0 and events[-1] == ('mount', '/dev')
            assert (('mkdir', '/dev') in events) == (mode == 'missing')
            count = len(events)
            assert runner.call('vfs_init', []) == 0 and len(events) == count
        else:
            assert result < 0 and runner.constants['initialized'] == 0
    print('VFS: root requirement, existing/missing /dev, errors and repeated init passed')


if __name__ == '__main__':
    option_tests()
    partition_tests()
    boot_tests()
    vfs_tests()
