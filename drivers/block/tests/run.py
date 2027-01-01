"""Run sector I/O against the real cache and two memory-backed disks."""
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[3]


def main():
    with tempfile.TemporaryDirectory(prefix="xuhe-block-") as tmp:
        exe = Path(tmp) / "test_io.exe"
        subprocess.run([
            "clang", "-std=gnu99", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", "fs/vfs/tests/host", "-idirafter", "include",
            "drivers/block/tests/test_io.c", "drivers/block/tests/host_pages.c",
            "drivers/device_number.c", "fs/vfs/tests/host/slab.c",
            "drivers/char/core/char_registry.c",
            "drivers/core/driver.c", "drivers/core/device.c",
            "drivers/core/bus.c", "drivers/core/class.c",
            "drivers/block/blk_registry.c",
            "drivers/block/blk_device.c", "drivers/block/blk_io.c",
            "drivers/block/blk_cache.c", "drivers/block/blk_compat.c",
            "-o", exe,
        ], cwd=ROOT, check=True)
        subprocess.run([exe], timeout=5, check=True)


if __name__ == "__main__":
    main()
