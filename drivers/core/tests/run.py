"""Exercise the device registry and partition registration without disk I/O."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def main():
    with tempfile.TemporaryDirectory(prefix="xuhe-devices-") as tmp:
        exe = Path(tmp) / "test_device.exe"
        subprocess.run([
            "clang", "-std=gnu99", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", "fs/vfs/tests/host", "-I", "drivers/block", "-idirafter", "include",
            "drivers/core/tests/test_device.c",
            "drivers/device_number.c", "fs/vfs/tests/host/slab.c",
            "drivers/core/driver.c", "drivers/core/device.c",
            "drivers/core/bus.c", "drivers/core/class.c",
            "drivers/bus/platform/platform.c", "drivers/bus/usb/usb.c",
            "drivers/char/core/char_registry.c",
            "drivers/char/core/char_device.c", "drivers/char/core/char_io.c",
            "drivers/block/blk_registry.c",
            "drivers/block/blk_device.c", "drivers/block/partition/partition.c",
            "fs/vfs/tests/host/blk_cache.c", "-o", exe,
        ], cwd=ROOT, check=True)
        for case in ("walk", "nested", "explicit", "drivers", "registry", "regions", "region_capacity",
                     "char_io", "partitions", "partition_capacity", "partition_region",
                     "capacity", "namespaces", "interfaces", "buses", "bus_capacity"):
            subprocess.run([exe, case], timeout=5, check=True)


if __name__ == "__main__":
    main()
