"""C interpreter and fixtures shared by the VFS host tests."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'drivers/char/tty'))
from test_terminals import Runner, Pointer, Objects, Ref, unwrap, pointer
from test_rootfs import text
from pycparser import c_ast as A, c_parser

HEADERS = ['include/device_id.h', 'include/bus.h', 'include/driver.h',
           'include/device_class.h', 'include/device.h', 'include/char_device.h', 'include/block_device.h',
           'include/vfs.h', 'fs/vfs/vfs_internal.h']
PREFIX = ('typedef unsigned int uint32_t; typedef int int32_t; '
          'typedef unsigned long long uint64_t; typedef unsigned short uint16_t; '
          'typedef unsigned char uint8_t; typedef unsigned int uintptr_t;')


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
                 operations=0, i_rdev=0, char_device=0, block_device=0,
                 private_data=0, super=0)
    value.update(fields)
    return value


def file():
    return dict(inode=0, flags=0, position=0, private_data=0, operations=0,
                references=0, next=0)


def ops(**fields):
    value = dict(open=0, read=0, write=0, seek=0, close=0, readdir=0)
    value.update(fields)
    return value


def superblock(files, root=None, **callbacks):
    operations = dict(sync=0, evict_inode=0, prune_inodes=0)
    operations.update(callbacks)
    root = root or inode(number=1, type=2, links=1)
    sb = dict(root=root, device=0, readonly=0, operations=operations, file_ops=files)
    root['super'] = sb
    return sb


class DeviceRunner(Runner):
    def stmt(self, node, env):
        if (isinstance(node, A.Decl) and isinstance(node.type, A.PtrDecl)
                and isinstance(node.type.type, A.PtrDecl)):
            env.setdefault('_double_pointers', set()).add(node.name)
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
        if isinstance(node, A.Cast) and getattr(node.to_type.type.type, 'names', []) == ['uintptr_t']:
            # Force collisions to exercise unlinking from a nonempty chain.
            return 0x1000
        if isinstance(node, A.UnaryOp) and node.op == 'sizeof' and isinstance(node.expr, A.Typename):
            return 32
        if isinstance(node, A.CompoundLiteral):
            name = node.type.type.type.names[0]
            return {'vfs_file_t': file, 'vfs_inode_t': inode}[name]()
        if isinstance(node, A.Assignment) and node.op == '=':
            target = self.ref(node.lvalue, env)
            value = self.expr(node.rvalue, env)
            # Preserve the address of a chain link when updating a pointer-to-pointer.
            if (isinstance(node.lvalue, A.ID)
                    and node.lvalue.name in env.get('_double_pointers', ())):
                target.put(value)
                return value
            value = unwrap(value)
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
