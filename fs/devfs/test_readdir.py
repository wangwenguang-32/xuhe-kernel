"""Run DevFS directory tests through vfs_open, vfs_readdir and vfs_close."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blocks", action="store_true",
                        help="also register disks before and after character devices")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="devfs-") as tmp:
        exe = Path(tmp) / "test_readdir.exe"
        build = ["clang", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                 "-I", "fs/vfs/tests/host", "-I", "drivers/block", "-idirafter", "include",
                 "fs/devfs/test_readdir.c", "fs/devfs/devfs.c", "fs/ramfs/ramfs.c",
                 "fs/vfs/tests/host/slab.c", *sorted((ROOT / "fs/vfs").glob("*.c")),
                 "drivers/char/mem/memdev.c",
                 "drivers/block/blk_registry.c",
                 "drivers/block/blk_device.c", "drivers/block/blk_io.c",
                 "fs/vfs/tests/host/blk_cache.c",
                 "drivers/device_number.c",
                 "drivers/core/driver.c", "drivers/core/device.c",
                 "drivers/core/bus.c", "drivers/core/class.c",
                 "drivers/bus/usb/usb.c",
                 "drivers/char/core/char_registry.c",
                 "drivers/char/core/char_device.c", "drivers/char/core/char_io.c",
                 "-o", exe]
        if subprocess.run(build, cwd=ROOT).returncode:
            return 2
        cases = [["--chars-first"], ["--disks-first"]] if args.blocks else [[]]
        for case in cases:
            result = subprocess.run([exe, *case], timeout=5)
            if result.returncode:
                return result.returncode
        return 0


if __name__ == "__main__":
    sys.exit(main())
