"""Check real guest-selftest guard/boot control flow without disk IO/build."""
from pathlib import Path
import re
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'init'))
from test_rootfs import BootInterpreter, Ref, Pointer, pointer, text
from pycparser import c_parser, c_ast as A


def clean(source):
    source = re.sub(r'#ifdef __cplusplus.*?#endif', '', source, flags=re.S)
    source = re.sub(r'/\*.*?\*/|//[^\n]*', '', source, flags=re.S)
    definitions = dict(re.findall(r'^#define (TEST_\w+) ([^\n]+)', source, re.M))
    lines, skip = [], False
    for line in source.splitlines():
        if skip or line.lstrip().startswith('#'):
            skip = line.rstrip().endswith(chr(92))
            continue
        lines.append(line)
    source = '\n'.join(lines)
    for _ in range(5):
        for name, value in definitions.items():
            source = re.sub(r'\b' + name + r'\b', lambda _: value, source)
    return re.sub(r'__attribute__\s*\(\(.*?\)\)', '', source, flags=re.S)


def functions():
    prefix = 'typedef unsigned int uint32_t; typedef int int32_t; '
    prefix += 'typedef unsigned long long uint64_t; typedef unsigned char uint8_t; '
    prefix += 'typedef unsigned short uint16_t; typedef struct block block_device_t;'
    prefix += 'typedef struct char_device char_device_t;'
    headers = ['include/device_id.h', 'include/vfs.h', 'include/ext2.h',
               'fs/ext2/ext2_internal.h', 'fs/vfs/vfs_internal.h']
    source = prefix + ''.join(clean((ROOT / p).read_text(encoding='utf-8')) for p in headers)
    source += clean((ROOT / 'fs/ext2/selftest.c').read_text(encoding='utf-8'))
    tree = c_parser.CParser().parse(source)
    return {f.decl.name: f for f in tree.ext if isinstance(f, A.FuncDef)}


class Runner(BootInterpreter):
    def ref(self, node, env):
        if isinstance(node, A.ID) and node.name == 'test_fs':
            return Ref(lambda: self.constants['test_fs'],
                       lambda v: self.constants.__setitem__('test_fs', v))
        return super().ref(node, env)


ERRORS = {'VFS_ERR_INVALID': -1, 'VFS_ERR_NOT_FOUND': -2,
          'VFS_ERR_BUSY': -9, 'VFS_ERR_NOT_DIRECTORY': -10,
          'VFS_INODE_DIRECTORY': 2, 'VFS_PATH_MAX': 128}


def preparation(actual):
    for mode in ('ok', 'exists', 'missing-device', 'whole-disk', 'mounted',
                 'occupied-mount', 'not-directory', 'lookup-error',
                 'mkdir-error', 'mount-error'):
        events, instances = [], {}
        device = {'parent': 0 if mode == 'whole-disk' else 1}
        if mode == 'mounted':
            instances[3] = {'vfs': {'device': 3}}
        def lookup(path, out):
            assert text(path) == '/ext2-test'
            events.append('lookup')
            if mode == 'lookup-error':
                return -11
            if mode in ('ok', 'mkdir-error', 'mount-error'):
                return -2
            out.put({'type': 1 if mode == 'not-directory' else 2})
            return 0
        def mkdir(path):
            events.append('mkdir')
            return -11 if mode == 'mkdir-error' else 0
        def mount(path, number):
            events.append('mount')
            if mode == 'mount-error':
                return -11
            instances[number] = {'vfs': {'device': number}}
            return 0
        runner = Runner(actual, {
            'blk_device_lookup': lambda _: 0 if mode == 'missing-device' else device,
            'ext2_find_instance': lambda n: instances.get(n, 0),
            'vfs_find_mount': lambda _: {'length': 10 if mode == 'occupied-mount' else 1},
            'vfs_lookup_path': lookup, 'vfs_mkdir': mkdir, 'ext2_mount': mount,
            'vfs_rmdir': lambda _: events.append('cleanup-directory') or 0,
        }, dict(ERRORS, test_fs=0))
        result = runner.call('prepare', [3])
        if mode in ('ok', 'exists'):
            assert result == 0
            count = len(events)
            assert runner.call('prepare', [3]) == 0 and len(events) == count
            assert runner.call('prepare', [4]) == -9 and len(events) == count
        else:
            assert result < 0 and runner.constants['test_fs'] == 0
            if mode in ('missing-device', 'whole-disk', 'mounted', 'occupied-mount'):
                assert not events
            assert ('cleanup-directory' in events) == (mode == 'mount-error')
    print('Selftest prepare: mounted-root rejection, target checks, mount failures and repeated use passed')


def boot(actual):
    for mode in ('off', 'bad-option', 'bad-path', 'missing', 'pass', 'fail'):
        calls = []
        def option(name, out, size):
            assert text(name) == 'ext2_selftest'
            if mode == 'off':
                return 0
            if mode == 'bad-option':
                return -1
            value = 'sda3' if mode == 'bad-path' else '/dev/sda3'
            for i, byte in enumerate(value.encode() + bytes([0])):
                out[i] = byte
            return 1
        def find(name):
            assert text(name) == 'sda3'
            calls.append('lookup')
            return 0 if mode == 'missing' else {'device_id': 3}
        def test(device):
            calls.append('run')
            assert device == 3
            return -123 if mode == 'fail' else 0
        runner = Runner(actual, {'boot_get_option': option, 'blk_device_find': find,
                                'ext2_selftest': test, 'printf': lambda *_: 0}, ERRORS)
        result = runner.call('ext2_selftest_boot', [])
        if mode == 'off':
            assert result == 0 and not calls
        elif mode == 'pass':
            assert result == 0 and calls == ['lookup', 'run']
        elif mode == 'fail':
            assert result == -123 and calls == ['lookup', 'run']
        else:
            assert result < 0 and 'run' not in calls
    for original in (0, -123):
        value = [original]
        out = Ref(lambda: value[0], lambda v: value.__setitem__(0, v))
        runner = Runner(actual, {'printf': lambda *_: 0}, ERRORS)
        runner.call('cleanup_error', [pointer('close'), -11, out])
        assert value[0] == (original or -11)
    print('Selftest boot: disabled by default, explicit target and failure propagation passed')


if __name__ == '__main__':
    actual = functions()
    preparation(actual)
    boot(actual)
