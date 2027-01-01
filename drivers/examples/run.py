"""Check both drivers for i386 and exercise them through a host-mounted DevFS."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def main():
    examples = ["drivers/examples/byte.c", "drivers/examples/ramdisk.c"]
    warnings = ["-Wall", "-Wextra", "-Werror"]
    subprocess.run(["clang", "@compile_flags.txt", *warnings, "-fsyntax-only",
                    *examples], cwd=ROOT, check=True)

    with tempfile.TemporaryDirectory(prefix="xuhe-drivers-") as tmp:
        exe = Path(tmp) / "demo.exe"
        subprocess.run([
            "clang", "-std=gnu99", "-O2", *warnings,
            "-I", "fs/vfs/tests/host", "-idirafter", "include",
            "drivers/examples/demo.c", *examples,
            "drivers/device_number.c",
            "drivers/core/driver.c", "drivers/core/device.c",
            "drivers/core/bus.c", "drivers/core/class.c",
            "drivers/char/core/char_registry.c",
            "drivers/char/core/char_device.c", "drivers/char/core/char_io.c",
            "drivers/block/blk_registry.c",
            "drivers/block/blk_device.c", "drivers/block/blk_io.c",
            "drivers/block/blk_cache.c", "drivers/block/tests/host_pages.c",
            "fs/devfs/devfs.c", "fs/ramfs/ramfs.c", "fs/vfs/tests/host/slab.c",
            *sorted((ROOT / "fs/vfs").glob("*.c")), "-o", exe,
        ], cwd=ROOT, check=True)
        subprocess.run([exe], timeout=5, check=True)


if __name__ == "__main__":
    main()
