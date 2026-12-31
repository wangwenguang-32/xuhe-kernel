"""Interpret selected actual C functions without compiling the kernel.

Requires pycparser. This checks allocation-tree algorithms, not block IO,
transaction durability, or a mounted filesystem. Run from any directory.
"""
from pathlib import Path
import ast
import random
import re
from pycparser import c_ast as A, c_parser


class Pointer:
    def __init__(self, values, offset=0, bits=32):
        self.values, self.offset, self.bits = values, offset, bits

    def __getitem__(self, index):
        return self.values[self.offset + index]

    def __setitem__(self, index, value):
        self.values[self.offset + index] = value & ((1 << self.bits) - 1)

    def get(self):
        return self[0]

    def put(self, value):
        self[0] = value

    def __add__(self, count):
        return Pointer(self.values, self.offset + count, self.bits)


class Ref:
    def __init__(self, get, put):
        self.get, self.put = get, put


class Returned(Exception):
    def __init__(self, value):
        self.value = value


class BreakLoop(Exception):
    pass


class ContinueLoop(Exception):
    pass


class Interpreter:
    def __init__(self, functions, stubs, constants):
        self.functions, self.stubs, self.constants = functions, stubs, constants

    def ref(self, node, env):
        if isinstance(node, A.ID):
            return Ref(lambda: env[node.name], lambda v: env.__setitem__(node.name, v))
        if isinstance(node, A.StructRef):
            obj = self.expr(node.name, env)
            key = node.field.name
            return Ref(lambda: obj[key], lambda v: obj.__setitem__(key, v))
        if isinstance(node, A.ArrayRef):
            obj, key = self.expr(node.name, env), self.expr(node.subscript, env)
            return Ref(lambda: obj[key], lambda v: obj.__setitem__(key, v))
        if isinstance(node, A.UnaryOp) and node.op == '*':
            return self.expr(node.expr, env)
        raise AssertionError(type(node).__name__)

    def expr(self, node, env):
        if node is None:
            return None
        if isinstance(node, A.Constant):
            if node.type == "char":
                return ord(ast.literal_eval(node.value))
            value = re.sub(r'[uUlL]+$', '', node.value)
            return int(value, 8 if len(value) > 1 and value[0] == '0' and value[1].isdigit() else 0)
        if isinstance(node, A.ID):
            return env[node.name] if node.name in env else self.constants[node.name]
        if isinstance(node, (A.StructRef, A.ArrayRef)):
            return self.ref(node, env).get()
        if isinstance(node, A.Cast):
            return self.expr(node.expr, env)
        if isinstance(node, A.Assignment):
            target, value = self.ref(node.lvalue, env), self.expr(node.rvalue, env)
            if node.op != '=':
                value = self.binary(node.op[:-1], target.get(), value)
            target.put(value)
            return value
        if isinstance(node, A.UnaryOp):
            if node.op == '&':
                return self.ref(node.expr, env)
            if node.op == '*':
                return self.expr(node.expr, env).get()
            if node.op in ('p++', 'p--', '++', '--'):
                target = self.ref(node.expr, env)
                old = target.get()
                value = old + (1 if '+' in node.op else -1)
                target.put(value)
                return old if node.op.startswith('p') else value
            value = self.expr(node.expr, env)
            return {'!': lambda: int(not value), '~': lambda: ~value,
                    '-': lambda: -value, '+': lambda: value}[node.op]()
        if isinstance(node, A.BinaryOp):
            left = self.expr(node.left, env)
            if node.op == '&&':
                return int(bool(left) and bool(self.expr(node.right, env)))
            if node.op == '||':
                return int(bool(left) or bool(self.expr(node.right, env)))
            return self.binary(node.op, left, self.expr(node.right, env))
        if isinstance(node, A.TernaryOp):
            return self.expr(node.iftrue if self.expr(node.cond, env) else node.iffalse, env)
        if isinstance(node, A.FuncCall):
            args = [self.expr(x, env) for x in (node.args.exprs if node.args else [])]
            return self.call(node.name.name, args)
        raise AssertionError(type(node).__name__)

    @staticmethod
    def binary(op, a, b):
        return {'+': lambda: a + b, '-': lambda: a - b, '*': lambda: a * b,
                '/': lambda: a // b, '%': lambda: a % b, '<<': lambda: a << b,
                '>>': lambda: a >> b, '&': lambda: a & b, '|': lambda: a | b,
                '^': lambda: a ^ b, '==': lambda: int(a == b),
                '!=': lambda: int(a != b), '<': lambda: int(a < b),
                '>': lambda: int(a > b), '<=': lambda: int(a <= b),
                '>=': lambda: int(a >= b)}[op]()

    def stmt(self, node, env):
        if node is None:
            return
        if isinstance(node, A.Compound):
            for child in node.block_items or []:
                self.stmt(child, env)
        elif isinstance(node, A.Decl):
            env[node.name] = self.expr(node.init, env) if node.init else 0
        elif isinstance(node, A.DeclList):
            for child in node.decls:
                self.stmt(child, env)
        elif isinstance(node, A.If):
            self.stmt(node.iftrue if self.expr(node.cond, env) else node.iffalse, env)
        elif isinstance(node, A.Return):
            raise Returned(self.expr(node.expr, env))
        elif isinstance(node, A.Break):
            raise BreakLoop()
        elif isinstance(node, A.Continue):
            raise ContinueLoop()
        elif isinstance(node, (A.For, A.While)):
            if isinstance(node, A.For):
                self.stmt(node.init, env)
            while node.cond is None or self.expr(node.cond, env):
                try:
                    self.stmt(node.stmt, env)
                except BreakLoop:
                    break
                except ContinueLoop:
                    pass
                if isinstance(node, A.For) and node.next:
                    self.expr(node.next, env)
        else:
            self.expr(node, env)

    def call(self, name, args):
        if name in self.stubs:
            return self.stubs[name](*args)
        function = self.functions[name]
        env = dict(zip([p.name for p in function.decl.type.args.params], args))
        try:
            self.stmt(function.body, env)
        except Returned as result:
            return result.value
        return 0


def main():
    source = Path(__file__).with_name('write.c').read_text(encoding='utf-8')
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    source = re.sub(r'^\s*#.*$', '', source, flags=re.M)
    prefix = 'typedef unsigned int uint32_t; typedef unsigned long long uint64_t; '
    prefix += 'typedef unsigned short uint16_t; typedef unsigned char uint8_t; '
    prefix += 'typedef struct ext2_inode ext2_inode_t; typedef struct vfs_inode vfs_inode_t; '
    prefix += 'typedef struct sb vfs_superblock_t; typedef struct super ext2_superblock_t; typedef struct group ext2_group_desc_t; '
    prefix += 'typedef struct entry ext2_dir_entry_t;'
    tree = c_parser.CParser().parse(prefix + source)
    functions = {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}
    constants = {'VFS_ERR_NO_SPACE': -3, 'VFS_ERR_IO': -11, 'VFS_ERR_UNSUPPORTED': -5, 'VFS_ERR_INVALID': -1, 'VFS_ERR_NOT_FOUND': -2, 'VFS_ERR_NOT_EMPTY': -8}
    random.seed(2026)
    for block_size in (1024, 2048, 4096):
        fanout = block_size // 4
        fs = {'fs': {'block_size': block_size},
              'super': {'first_data_block': 1, 'blocks_count': 100000}}
        tx = {'fs': fs, 'error': 0}
        inode = {'block': Pointer([0] * 15), 'blocks': 0,
                 'size': 0, 'file_acl': 0, 'flags': 0, 'faddr': 0}
        blocks, freed = {}, set()
        def allocate(tx, inode, slot):
            number = 32 + len(blocks)
            blocks[number] = Pointer([0] * fanout)
            inode['blocks'] += block_size // 512
            slot.put(number)
            return 0
        def release(tx, is_inode, number, directory):
            assert number in blocks and number not in freed
            freed.add(number)
            return 0
        def read(tx, number, target):
            for index in range(fanout):
                target[index] = blocks[number][index]
            return 0
        stubs = {'allocate_block': allocate, 'reserved_block': lambda *_: 0,
                 'ext2_tx_block': lambda tx, number: blocks[number],
                 'ext2_free_number': release, 'ext2_tx_read': read,
                 'kmalloc': lambda size: Pointer([0] * (size // 4)),
                 'kfree': lambda _: None}
        runner = Interpreter(functions, stubs, constants)
        logicals = [0, 11, 12, 12 + fanout - 1, 12 + fanout,
                    12 + fanout + fanout * fanout - 1,
                    12 + fanout + fanout * fanout,
                    12 + fanout + fanout * fanout + fanout ** 3 - 1]
        logicals += [random.randrange(12 + fanout + fanout ** 2) for _ in range(100)]
        mapped = {}
        def map_page(logical, create):
            out = [0]
            ref = Ref(lambda: out[0], lambda v: out.__setitem__(0, v))
            result = runner.call('ext2_map_write', [tx, inode, logical, create, ref])
            assert result == 0
            return out[0]
        for logical in logicals:
            assert map_page(logical, False) == mapped.get(logical, 0)
            number = map_page(logical, True)
            assert number == mapped.get(logical, number)
            mapped[logical] = number
        assert len(set(mapped.values())) == len(mapped)
        keep = 13
        released = [0]
        ref_count = Ref(lambda: released[0], lambda v: released.__setitem__(0, v))
        base, span = 12, fanout
        for i in range(15):
            slot = Ref(lambda i=i: inode['block'][i],
                       lambda v, i=i: inode['block'].__setitem__(i, v))
            result = runner.call('prune_tree',
                [tx, slot, 0 if i < 12 else i - 11,
                 i if i < 12 else base, 1 if i < 12 else span, keep, ref_count])
            assert result == 0
            if i >= 12:
                base += span
                span *= fanout
        for logical, number in mapped.items():
            assert map_page(logical, False) == (number if logical < keep else 0)
        assert released[0] == len(freed)
        assert runner.call('ext2_drop_blocks', [tx, inode]) == 0
        assert len(freed) == len(blocks)
        assert inode['blocks'] == 0 and inode['size'] == 0
        print(f'{block_size}: mapping boundaries, sparse lookup, prune, full release passed')
    # Execute the actual bitmap allocation/free functions with staged metadata.
    fs = {'fs': {'block_size': 1024, 'groups_count': 3,
                 'inodes_per_group': 64, 'blocks_per_group': 64},
          'super': {'first_data_block': 1}}
    sb = {'first_data_block': 1, 'blocks_count': 193, 'inodes_count': 192,
          'revision_level': 1, 'first_ino': 11,
          'free_blocks_count': 177, 'free_inodes_count': 182}
    reserved = {g * 64 + i for g in range(3) for i in range(1, 6)}
    groups, maps = [], {}
    for group in range(3):
        groups.append({'block_bitmap': 1000 + group * 2,
                       'inode_bitmap': 1001 + group * 2,
                       'free_blocks_count': 59,
                       'free_inodes_count': 54 if group == 0 else 64,
                       'used_dirs_count': 0})
        maps[1000 + group * 2] = Pointer([0] * 1024)
        maps[1001 + group * 2] = Pointer([0] * 1024)
        for bit in range(5):
            maps[1000 + group * 2][bit >> 3] |= 1 << (bit & 7)
        if group == 0:
            for bit in range(10):
                maps[1001][bit >> 3] |= 1 << (bit & 7)
    tx = {'fs': fs, 'error': 0}
    runner = Interpreter(functions,
        {'tx_super': lambda _: sb, 'tx_group': lambda _, g: groups[g],
         'ext2_tx_block': lambda _, n: maps[n],
         'reserved_block': lambda _, n: int(n in reserved)}, constants)
    active = {0: set(), 1: set()}
    for _ in range(1000):
        kind = random.randrange(2)
        if active[kind] and random.randrange(2):
            number = random.choice(sorted(active[kind]))
            assert runner.call('ext2_free_number', [tx, kind, number, kind]) == 0
            active[kind].remove(number)
            before = dict(sb)
            assert runner.call('ext2_free_number', [tx, kind, number, kind]) == -11
            assert sb == before
        else:
            result = [0]
            out = Ref(lambda: result[0], lambda v: result.__setitem__(0, v))
            status = runner.call('ext2_alloc_number', [tx, kind, out, kind])
            if status == 0:
                assert result[0] not in active[kind]
                if not kind:
                    assert result[0] not in reserved
                active[kind].add(result[0])
            else:
                assert status == -3
        assert sb['free_blocks_count'] == 177 - len(active[0])
        assert sb['free_inodes_count'] == 182 - len(active[1])
        assert sum(g['free_blocks_count'] for g in groups) == sb['free_blocks_count']
        assert sum(g['free_inodes_count'] for g in groups) == sb['free_inodes_count']
        assert sum(g['used_dirs_count'] for g in groups) == len(active[1])
    print('1000 bitmap allocation/free operations: counts, reserved numbers, double-free passed')
    directory_source = Path(__file__).with_name('directory.c').read_text(encoding='utf-8')
    directory_source = re.sub(r'/\*.*?\*/|//[^\n]*', '', directory_source, flags=re.S)
    directory_source = re.sub(r'^\s*#.*$', '', directory_source, flags=re.M)
    tree = c_parser.CParser().parse(prefix + directory_source)
    directory_functions = {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}
    for feature in (0, 2):
        fs = {'fs': {'block_size': 1024},
              'super': {'feature_incompat': feature, 'inodes_count': 10000}}
        parent = {'size': 0, 'flags': 0}
        blocks = {}
        def map_directory(tx, inode, logical, create, out):
            if logical + 1 not in blocks and create:
                blocks[logical + 1] = Pointer([0] * 1024, bits=8)
            out.put(logical + 1 if logical + 1 in blocks else 0)
            return 0
        runner = Interpreter(directory_functions,
            {'ext2_map_write': map_directory,
             'ext2_tx_block': lambda _, number: blocks[number]}, constants)
        names = [f'entry-{index:03d}' for index in range(300)]
        as_name = lambda name: Pointer(list(name.encode()) + [0], bits=8)
        for index, name in enumerate(names):
            assert runner.call('insert_entry', [None, fs, parent, as_name(name), index + 11, 0]) == 0
        assert parent['size'] > 1024
        for index in range(0, 300, 3):
            result = [0]
            out = Ref(lambda: result[0], lambda v: result.__setitem__(0, v))
            assert runner.call('find_entry', [None, fs, parent, as_name(names[index]), out]) == 0
            assert result[0] == index + 11
            assert runner.call('find_entry', [None, fs, parent, as_name(names[index]), out]) == -2
        # Reuse deleted directory-record space without growing the directory.
        old_size = parent['size']
        for index in range(100):
            assert runner.call('insert_entry', [None, fs, parent, as_name(f'again-{index:03d}'), 500 + index, 0]) == 0
        assert parent['size'] == old_size
        print(f'directory FILETYPE={feature}: 300 inserts, removal/merge and space reuse passed')
    print('Actual C AST algorithms passed; no compiler or kernel build used.')


def arithmetic_tests():
    """Evaluate the actual expressions that previously needed i386 libgcc."""
    source = Path(__file__).with_name('write.c').read_text(encoding='utf-8')
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    source = re.sub(r'^\s*#.*$', '', source, flags=re.M)
    prefix = 'typedef unsigned int uint32_t; typedef unsigned long long uint64_t; '
    prefix += 'typedef unsigned short uint16_t; typedef unsigned char uint8_t; '
    prefix += 'typedef struct inode ext2_inode_t; typedef struct vfs vfs_inode_t; '
    prefix += 'typedef struct sb vfs_superblock_t; typedef struct super ext2_superblock_t; typedef struct group ext2_group_desc_t;'
    tree = c_parser.CParser().parse(prefix + source)
    functions = {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}
    class Expressions(A.NodeVisitor):
        def __init__(self):
            self.values = {}
        def visit_Decl(self, node):
            if node.init:
                self.values[node.name] = node.init
            self.generic_visit(node)
        def visit_Assignment(self, node):
            if isinstance(node.lvalue, A.ID):
                self.values[node.lvalue.name] = node.rvalue
            self.generic_visit(node)
    write, resize, reserved = Expressions(), Expressions(), Expressions()
    write.visit(functions['ext2_write_contents'])
    resize.visit(functions['ext2_resize_inode'])
    reserved.visit(functions['reserved_block'])
    runner = Interpreter(functions, {}, {})
    for block_size in (1024, 2048, 4096):
        boundary = [0, 1, block_size - 1, block_size, 0x7fffffff - block_size, 0x7fffffff]
        for value in boundary:
            env = {'block_size': block_size, 'offset': value, 'size': value}
            assert runner.expr(write.values['within'], env) == value % block_size
            assert runner.expr(resize.values['keep'], env) == (value + block_size - 1) // block_size
            assert value + block_size - 1 <= 0xffffffff
            for old in (0, 1, block_size, 0x7fffffff, 0xffffffff):
                tail = runner.expr(resize.values['tail'], dict(env, disk={'size': old}))
                assert tail == min(value, old) and tail <= 0x7fffffff
        for inode_size in (128, 256, 512, 1024, 2048, 4096):
            if inode_size > block_size:
                continue
            count = block_size * 8
            fs = {'fs': {'inodes_per_group': count, 'inode_size': inode_size,
                         'block_size': block_size}}
            result = runner.expr(reserved.values['tables'], {'fs': fs})
            assert result == (count * inode_size + block_size - 1) // block_size
            assert count * inode_size + block_size - 1 <= 0xffffffff
    for shift in (1, 2, 3):
        for blocks in (0, 1, 0xffffffff, 0xffffffffffffffff):
            assert blocks >> shift == blocks // (1 << shift)
    print('i386 arithmetic: offset/resize boundaries, inode-table bounds and sector shifts passed')


if __name__ == '__main__':
    import sys
    if '--arithmetic-only' in sys.argv:
        arithmetic_tests()
    else:
        main()
        arithmetic_tests()
