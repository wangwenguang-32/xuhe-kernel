"""Exercise filesystem-owned open paths without a compiler or disk IO."""
import sys

sys.dont_write_bytecode = True
from test_devices import (DeviceRunner, parse, constants, inode, file, ops,
                          Pointer, Objects, Ref, unwrap, pointer, text)


def ramfs_tests():
    values = constants()
    def node():
        return dict(inode=inode(), parent=0, name=Pointer([0] * 128, bits=8), data=0)
    freed = []
    runner = DeviceRunner(parse(['fs/ramfs/ramfs.c']), {
        'kzalloc': lambda n: Pointer([0] * n, bits=8),
        'kfree': lambda p: freed.append(p) if p else None,
    }, dict(values, NODES=64, MAX_FILE_SIZE=65536, next_number=1,
            root_node=node(), nodes=Objects([node() for _ in range(64)])))
    runner.constants['evict_inode'] = lambda *a: runner.call('evict_inode', a)
    runner.constants['ramfs_inode_operations'] = dict(
        lookup=lambda *a: runner.call('lookup', a),
        create=lambda *a: runner.call('create_file', a),
        mkdir=lambda *a: runner.call('create_directory', a))
    root = unwrap(runner.call('root_inode', [0]))
    result = [0]
    out = Ref(lambda: result[0], lambda value: result.__setitem__(0, value))
    assert runner.call('create_directory', [root, pointer('home'), out]) == 0
    home = unwrap(result[0])
    assert runner.call('create_directory', [home, pointer('user'), out]) == 0
    def open_path(path, flags=3):
        handle = file()
        return runner.call('open_file', [0, pointer(path), flags, handle]), handle
    status, handle = open_path('/home/user/file', 7)
    assert status == 0 and handle['inode']['type'] == 1 and handle['seekable']
    assert runner.call('write_file', [handle, pointer('payload'), 7]) == 7
    status, other = open_path('/home/user/file', 5)
    assert status == 0 and other['inode'] is handle['inode']
    assert other['inode']['size'] == 7
    data = Pointer([0] * 7, bits=8)
    assert runner.call('read_file', [other, data, 7]) == 7
    assert bytes(data.values) == b'payload'
    assert open_path('/home/user/file/child', 7)[0] == values['VFS_ERR_NOT_DIRECTORY']
    assert open_path('/missing/child', 7)[0] == values['VFS_ERR_NOT_FOUND']
    assert open_path('/home/user/missing', 1)[0] == values['VFS_ERR_NOT_FOUND']
    assert open_path('/home/user', 1)[0] == values['VFS_ERR_ACCESS']
    assert open_path('/', 1)[0] == values['VFS_ERR_BUSY']
    assert open_path('/' + 'a' * 128, 7)[0] == values['VFS_ERR_INVALID']
    status, truncated = open_path('/home/user/file', 11)
    assert status == 0 and truncated['inode'] is handle['inode']
    assert truncated['inode']['size'] == 0 and len(freed) == 1
    assert not truncated['inode']['private_data']['data']
    assert open_path('/home/user/file', 1)[1]['inode']['size'] == 0
    print('RAMFS actual C: nested lookup/create, shared inode, read/write, truncate and invalid parents passed')


def ext2_tests():
    actual = parse(['include/ext2.h', 'fs/ext2/ext2_internal.h', 'fs/ext2/inode.c'])
    values = constants()
    for mode in ('existing', 'create', 'missing', 'missing-parent', 'not-directory',
                 'io-error', 'create-error', 'readonly', 'failed', 'truncate',
                 'truncate-error', 'directory', 'root-error'):
        fs = dict(readonly=int(mode == 'readonly'), failed=int(mode == 'failed'))
        root, directory, regular = inode(type=2), inode(type=2), inode(type=1, size=99)
        events = []
        def root_inode(context):
            assert context is fs
            events.append('root')
            return 0 if mode == 'root-error' else root
        def lookup(parent, name, out):
            parent, name = unwrap(parent), text(name)
            events.append(('lookup', name))
            if parent is root:
                assert name == 'dir'
                if mode == 'missing-parent':
                    return values['VFS_ERR_NOT_FOUND']
                out.put(regular if mode == 'not-directory' else directory)
                return 0
            assert parent is directory and name == 'file'
            if mode == 'io-error':
                return values['VFS_ERR_IO']
            if mode in ('create', 'missing', 'create-error'):
                return values['VFS_ERR_NOT_FOUND']
            out.put(directory if mode == 'directory' else regular)
            return 0
        def create(parent, name, out):
            assert unwrap(parent) is directory and text(name) == 'file'
            events.append('create')
            if mode == 'create-error':
                return values['VFS_ERR_NO_SPACE']
            out.put(regular)
            return 0
        def truncate(target):
            assert unwrap(target) is regular
            events.append('truncate')
            if mode == 'truncate-error':
                return values['VFS_ERR_IO']
            regular['size'] = 0
            return 0
        runner = DeviceRunner(actual, dict(root_inode=root_inode,
            lookup_inode=lookup, create_file=create,
            ext2_inode_instance=lambda target: fs,
            ext2_truncate_inode=truncate), values)
        flags = 3 | (4 if mode in ('create', 'missing-parent', 'io-error', 'create-error') else 0)
        if mode.startswith('truncate'):
            flags |= 8
        handle = file()
        result = runner.call('open_file', [fs, pointer('/dir/file'), flags, handle])
        if mode in ('existing', 'create', 'truncate'):
            assert result == 0 and handle['inode'] is regular and handle['seekable']
            assert ('create' in events) == (mode == 'create')
            assert ('truncate' in events) == (mode == 'truncate')
        else:
            expected = {'missing': -2, 'missing-parent': -2, 'not-directory': -10,
                        'io-error': -11, 'create-error': -3, 'readonly': -12,
                        'failed': -12, 'truncate-error': -11, 'directory': -4,
                        'root-error': -1}[mode]
            assert result == expected, (mode, result, events)
            assert not handle['inode']
            assert ('create' in events) == (mode == 'create-error')
        assert events.count('root') == 1
    print('Ext2 actual C open path: traversal/create, error propagation, read-only/failed state and truncate passed')


if __name__ == '__main__':
    ramfs_tests()
    ext2_tests()
    print('Actual C AST checks passed; no kernel build or disk IO performed.')
