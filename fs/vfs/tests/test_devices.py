"""Check VFS handle lifetime, device routing and metadata queries."""
import sys

sys.dont_write_bytecode = True
from vfs_runner import (DeviceRunner, Objects, Pointer, Ref, constants, file,
                        inode, ops, parse, pointer, superblock, text, unwrap)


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
    pins = {}
    def pin(dev):
        key = id(unwrap(dev))
        pins[key] = pins.get(key, 0) + 1
        return 0
    def unpin(dev):
        key = id(unwrap(dev))
        assert pins[key] > 0
        pins[key] -= 1
    def block_io(device, lba, buf, count):
        events.append(('block', unwrap(device), lba, count))
        return 0
    stubs = {
        'char_device_get_ref': pin, 'char_device_put_ref': unpin,
        'blk_device_get_ref': pin, 'blk_device_put_ref': unpin,
        'char_device_find': lambda name: find(characters, name),
        'blk_device_find': lambda name: find(blocks, name),
        'char_device_registered': lambda dev: any(unwrap(dev) is d for d in characters.values()),
        'char_device_lookup': lambda identifier: lookup(characters, identifier, 'char'),
        'blk_device_lookup': lambda identifier: lookup(blocks, identifier, 'block'),
        'blk_read_device': block_io, 'blk_write_device': block_io,
        'blk_device_count': lambda: len(blocks), 'blk_sync': lambda: 0,
    }
    live, init_calls = {}, []
    def alloc(cache):
        handle = file()
        live[id(handle)] = handle
        return handle
    def release(cache, handle):
        assert live.pop(id(handle)) is handle
        # Reclaimed slab memory must never be inspected by VFS.
        handle.clear()
        return 0
    stubs.update(kmem_cache_alloc=alloc, kmem_cache_free=release,
                 kmem_cache_init=lambda *_: init_calls.append(1) or 0)
    sources = ['fs/vfs/mount.c', 'fs/vfs/path.c', 'fs/vfs/inode.c', 'fs/vfs/file.c']
    vfs = DeviceRunner(parse(sources),
                       dict(stubs), dict(values, MOUNTS=8, mount_count=0, initialized=0,
                       NAMESPACE_MKDIR=0, NAMESPACE_UNLINK=1, NAMESPACE_RMDIR=2,
                       file_cache={}, FILE_BUCKETS=64, open_files=Objects([0] * 64),
                       mounts=Objects([dict(path=Pointer([0] * 128, bits=8), length=0,
                       super=0) for _ in range(8)])))
    devfs = DeviceRunner(parse(['fs/devfs/devfs.c', 'drivers/char/core/char_io.c']), stubs,
                        dict(values, DEVFS_INODES=64, INT32_MAX=0x7fffffff,
                             device_inodes=Objects([inode() for _ in range(64)])))
    directory_ops = dict(lookup=lambda *args: devfs.call('lookup', args))
    devfs.constants.update(directory_operations=directory_ops,
                           root=inode(number=1, type=2, links=1, operations=directory_ops))
    dev_ops = ops(open=lambda *a: devfs.call('open_device', a),
                  close=lambda *a: devfs.call('close_device', a),
                  read=lambda *a: devfs.call('read_device', a),
                  write=lambda *a: devfs.call('write_device', a),
                  seek=lambda *a: devfs.call('seek_device', a))
    dev_super = superblock(dev_ops, devfs.constants['root'],
                           sync=lambda sb: devfs.call('sync_devices', [sb]))
    devfs.constants['devfs_superblock'] = dev_super
    bad_super = superblock(dev_ops)
    bad_super['root']['super'] = dev_super
    assert vfs.call('vfs_mount', [pointer('/invalid'), bad_super]) == values['VFS_ERR_INVALID']
    assert not init_calls
    vfs.stubs['kmem_cache_init'] = lambda *_: -1
    assert vfs.call('vfs_mount', [pointer('/dev'), dev_super]) == values['VFS_ERR_NO_SPACE']
    assert vfs.constants['mount_count'] == 0
    vfs.stubs['kmem_cache_init'] = stubs['kmem_cache_init']
    assert vfs.call('vfs_mount', [pointer('/dev'), dev_super]) == 0
    assert vfs.call('vfs_mount', [pointer('/dev'), dev_super]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_mount', [pointer('//dev/./'), dev_super]) == values['VFS_ERR_INVALID']
    assert vfs.constants['mount_count'] == 1

    def open_path(path, flags=3):
        result = [0]
        out = Ref(lambda: result[0], lambda value: result.__setitem__(0, value))
        status = vfs.call('vfs_open', [pointer(path), flags, out])
        return status, unwrap(result[0])
    def buffer(size):
        return Pointer([0] * size, bits=8)

    info = dict(size=123)
    for path, error in [(0, 'VFS_ERR_INVALID'), (pointer('dev'), 'VFS_ERR_INVALID'),
                        (pointer('/dev/missing'), 'VFS_ERR_NOT_FOUND'),
                        (pointer('/dev/tty1/child'), 'VFS_ERR_NOT_DIRECTORY')]:
        assert vfs.call('vfs_stat', [path, info]) == values[error]
    assert vfs.call('vfs_stat', [pointer('/dev'), 0]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_fstat', [0, info]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_fstat', [file(), info]) == values['VFS_ERR_INVALID']
    assert info == dict(size=123)
    assert vfs.call('vfs_stat', [pointer('//dev/./sda2'), info]) == 0
    assert info['size'] == 4096 and info['device'] == 0 and info['rdev'] == partition['device_id']
    assert not live and not lookups

    status, first = open_path('/dev/tty1')
    assert status == 0 and first['inode']['i_rdev'] == 0x10000
    assert first['inode']['type'] == 3 and not first['inode']['private_data']
    assert first['inode']['char_device'] is characters['tty1']
    assert first['inode']['super'] is dev_super and not first['private_data']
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
    assert pins[id(characters['tty1'])] == 2
    assert vfs.call('vfs_close', [first]) == 0 and shared['references'] == 1
    assert vfs.call('vfs_close', [second]) == 0 and not shared['references']
    assert vfs.call('vfs_read', [first, buffer(1), 1]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_fstat', [first, info]) == values['VFS_ERR_INVALID']
    assert info['size'] == 4096
    print('Character: inode/number binding, cached callbacks, AGAIN, shared inode and close passed')
    # fork retains the same open file description, including offset/state.
    status, inherited = open_path('/dev/tty1')
    assert status == 0 and inherited['references'] == 1
    shared = inherited['inode']
    assert vfs.call('vfs_file_get', [inherited]) == 0
    assert inherited['references'] == 2 and shared['references'] == 1
    assert pins[id(characters['tty1'])] == 1
    assert vfs.call('vfs_close', [inherited]) == 0
    assert id(inherited) in live and inherited['references'] == 1
    assert vfs.call('vfs_write', [inherited, pointer('x'), 1]) == 1
    inherited['references'] = 0xffffffff
    assert vfs.call('vfs_file_get', [inherited]) == values['VFS_ERR_INVALID']
    inherited['references'] = 1
    assert vfs.call('vfs_close', [inherited]) == 0
    assert not shared['references'] and id(inherited) not in live
    assert vfs.call('vfs_file_get', [inherited]) == values['VFS_ERR_INVALID']
    print('fork file lifetime: shared open handle survives first close and releases inode on last close passed')


    status, held = open_path('/dev/tty1')
    assert status == 0
    shared = held['inode']
    previous = events.count(('name', 'sda2'))
    status, disk = open_path('/dev/sda2')
    assert events.count(('name', 'sda2')) == previous + 2
    assert status == 0 and disk['inode']['i_rdev'] == partition['device_id']
    assert disk['inode']['i_rdev'] == shared['i_rdev']
    assert disk['inode']['number'] != shared['number']
    assert disk['inode']['type'] == 4 and disk['inode'] is not shared
    assert disk['inode']['block_device'] is partition
    assert disk['inode']['super'] is dev_super and not disk['private_data']
    assert disk['operations'] is held['operations'] is dev_ops
    assert vfs.call('vfs_seek', [disk, 1024]) == 0
    assert vfs.call('vfs_read', [disk, buffer(512), 512]) == 512
    assert events[-1] == ('block', partition, 2, 1) and disk['position'] == 1536
    assert vfs.call('vfs_write', [disk, buffer(1), 1]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_seek', [disk, 1]) == values['VFS_ERR_INVALID']
    assert disk['position'] == 1536
    assert vfs.call('vfs_seek', [disk, 4096]) == 0
    assert vfs.call('vfs_read', [disk, buffer(512), 512]) == 0
    assert vfs.call('vfs_write', [disk, buffer(512), 512]) == values['VFS_ERR_NO_SPACE']
    assert vfs.call('vfs_truncate', [disk, 0]) == values['VFS_ERR_UNSUPPORTED']
    assert vfs.call('vfs_close', [disk]) == 0
    assert vfs.call('vfs_close', [held]) == 0
    print('Block: equal IDs in different classes, partition object, alignment, EOF and bounds passed')

    for path, flags in [('/dev/tty1', 7), ('/dev/tty1', 11),
                        ('/dev/missing', 1), ('/dev/tty1/child', 1)]:
        status, result = open_path(path, flags)
        assert status < 0 and not result
    status, write_only = open_path('/dev/tty2', 2)
    assert status == 0
    assert vfs.call('vfs_fstat', [write_only, 0]) == values['VFS_ERR_INVALID']
    assert vfs.call('vfs_fstat', [write_only, info]) == 0
    assert info['type'] == 3 and info['size'] == 0
    assert vfs.call('vfs_read', [write_only, buffer(1), 1]) == values['VFS_ERR_ACCESS']
    assert vfs.call('vfs_close', [write_only]) == 0
    status, no_reader = open_path('/dev/tty2', 1)
    assert status == 0
    assert vfs.call('vfs_read', [no_reader, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
    assert vfs.call('vfs_close', [no_reader]) == 0
    for value, expected in [(-1, -1), (-2, -2), (-3, -5), (-4, -6), (-5, -7), (-6, -3), (-99, -11), (7, 7)]:
        assert devfs.call('character_result', [value]) == expected
    print('Failures: missing nodes, create/truncate, permissions and error translation passed')

    # Other filesystems retain ownership of opening every inode type.
    # VFS must not intercept their device inodes or query registries for them.
    sentinel = object()
    custom_inode = inode(number=99, type=3, i_rdev=0x10001, private_data=sentinel)
    def custom_open(context, path, flags, handle):
        assert context is custom_sb and text(path) == '/console'
        events.append(('custom-open', custom_inode['type']))
        return values['VFS_ERR_UNSUPPORTED']
    custom_ops = ops(open=custom_open)
    custom_sb = superblock(custom_ops, sync=lambda sb: events.append(('sync', sb)) or 0)
    custom_inode['super'] = custom_sb
    assert vfs.call('vfs_mount', [pointer('/nodes'), custom_sb]) == 0
    assert init_calls == [1]
    assert vfs.call('vfs_sync', []) == 0 and events[-1][1] is custom_sb
    lookup_count = len(lookups)
    for kind in (3, 4):
        custom_inode['type'] = kind
        assert open_path('/nodes/console')[0] == values['VFS_ERR_UNSUPPORTED']
        assert events[-1] == ('custom-open', kind)
        assert len(lookups) == lookup_count
    assert custom_inode['private_data'] is sentinel
    assert vfs.call('vfs_mount', [pointer('/invalid'), superblock(ops())]) == values['VFS_ERR_INVALID']

    # DEVFS alone handles resolving device numbers and binding callbacks.
    custom_inode.update(type=3, i_rdev=0x10001)
    custom = file()
    assert devfs.call('devfs_open_inode', [custom_inode, 3, custom]) == 0
    assert custom_inode['char_device'] is characters['tty2']
    assert custom_inode['private_data'] is sentinel
    devfs.call('close_device', [custom])
    custom_inode['i_rdev'] = 0x90009
    assert devfs.call('devfs_open_inode', [custom_inode, 3, file()]) == values['VFS_ERR_NOT_FOUND']

    # Non-device inodes still use the filesystem open/read/write callbacks.
    custom_inode.update(type=1, i_rdev=0)
    def regular_open(context, path, flags, handle):
        assert context is custom_sb and text(path) == '/console'
        handle = unwrap(handle); handle['inode'] = custom_inode
        return 0
    custom_ops.update(open=regular_open,
                      read=lambda f, b, n: events.append(('regular', n)) or n)
    status, regular = open_path('/nodes/console', 1)
    assert status == 0 and regular['operations'] is custom_ops
    assert vfs.call('vfs_read', [regular, buffer(4), 4]) == 4
    assert events[-1] == ('regular', 4)
    custom_sb['device'] = 0x20001
    metadata = dict(number=99, type=1, mode=0o640, uid=123456, gid=678901, links=2,
                    size=2**34 + 5, blocks=8, atime=11, mtime=22, ctime=33)
    custom_inode.update(metadata)
    assert vfs.call('vfs_fstat', [regular, info]) == 0
    assert info == dict(metadata, device=0x20001, rdev=0)
    assert regular['references'] == 1 and custom_inode['references'] == 1
    print('Stat: lookup without open, handle validation, metadata and errors passed')
    assert vfs.call('vfs_close', [regular]) == 0
    print('Filesystem routing: DEVFS-only device binding, no VFS type interception and regular files passed')
    # Inode truncate, read-only transitions and last-close eviction.
    custom_inode['operations'] = dict(truncate=lambda node, n: node.update(size=n) or 0)
    custom_sb['operations']['evict_inode'] = lambda node: events.append(('evict', node))
    custom_ops['close'] = lambda handle: events.append(('close', handle['inode']))
    status, regular = open_path('/nodes/console')
    assert status == 0 and vfs.call('vfs_truncate', [regular, 37]) == 0
    assert custom_inode['size'] == 37
    custom_sb['readonly'] = 1
    assert vfs.call('vfs_truncate', [regular, 0]) == values['VFS_ERR_READ_ONLY']
    assert vfs.call('vfs_write', [regular, buffer(1), 1]) == values['VFS_ERR_READ_ONLY']
    assert open_path('/nodes/console', 2)[0] == values['VFS_ERR_READ_ONLY']
    assert vfs.call('vfs_mkdir', [pointer('/nodes/child')]) == values['VFS_ERR_READ_ONLY']
    assert vfs.call('vfs_file_get', [regular]) == 0
    before = len(events)
    assert vfs.call('vfs_close', [regular]) == 0 and len(events) == before
    assert vfs.call('vfs_close', [regular]) == 0
    assert events[before:] == [('close', custom_inode), ('evict', custom_inode)]
    assert vfs.call('vfs_close', [regular]) == values['VFS_ERR_INVALID']
    custom_sb['readonly'] = 0
    custom_inode['super'] = dev_super
    assert open_path('/nodes/console')[0] == values['VFS_ERR_INVALID']
    assert events[-1] == ('close', custom_inode) and not live
    print('Superblock ownership, sync, read-only transitions, inode truncate and eviction passed')
    # Simulated slab allocation failure and more opens than the old fixed limit.
    handles = []
    for _ in range(80):
        status, handle = open_path('/dev/tty1')
        assert status == 0
        handles.append(handle)
    vfs.stubs['kmem_cache_alloc'] = lambda _: 0
    assert open_path('/dev/tty1')[0] == values['VFS_ERR_NO_SPACE']
    vfs.stubs['kmem_cache_alloc'] = alloc
    assert handles[0]['inode']['references'] == 80
    for handle in handles:
        assert vfs.call('vfs_close', [handle]) == 0
    assert not live and not any(vfs.constants['open_files'].values)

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
    assert len(live) == 1
    saved_inode['references'] = 1
    assert vfs.call('vfs_close', [held]) == 0

    assert not any(pins.values())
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
    assert not live
    print('Lifetime: 80 concurrent handles, inode pool exhaustion, failed-open cleanup and IO-failure positions passed')
    for kind in (values['VFS_INODE_REGULAR'], values['VFS_INODE_DIRECTORY'], 99):
        invalid = file()
        invalid['inode'] = inode(type=kind)
        assert devfs.call('read_device', [invalid, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
        assert devfs.call('write_device', [invalid, buffer(1), 1]) == values['VFS_ERR_UNSUPPORTED']
    print('Unified IO: shared device operation table, type dispatch and unsupported inode rejection passed')

    # A parent mount may be added before or after a more specific child.
    root, nested = superblock(dev_ops), superblock(dev_ops)
    assert vfs.call('vfs_mount', [pointer('/'), root]) == 0
    assert vfs.call('vfs_mount', [pointer('/dev/disk'), nested]) == 0
    for path, expected in [('/device', root), ('/dev/disks', dev_super),
                           ('/dev/disk', nested), ('/dev/disk/part', nested)]:
        mount = unwrap(vfs.call('vfs_find_mount', [pointer(path)]))
        assert mount['super'] is expected, path
    print('Mounts: normalized duplicates and longest component prefixes passed')
    print('Actual C AST checks passed; no kernel build or disk IO performed.')


if __name__ == '__main__':
    main()
