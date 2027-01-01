"""Regression tests for null, zero, full and DevFS sync."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[3]
DRIVER = Path("drivers/char/mem")
CASES = ["registration", "null_read", "discard_write", "zero_read",
         "full_write", "sync_devices"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("step", type=int, nargs="?", choices=range(len(CASES)),
                        help="Optional index into " + ", ".join(CASES))
    args = parser.parse_args()
    steps = [args.step] if args.step is not None else range(len(CASES))
    clang = shutil.which("clang")
    if not clang:
        parser.error("找不到 clang，请检查 PATH")

    # Check the actual kernel target separately from the native test program.
    driver = DRIVER / "memdev.c"
    checks = [clang, "@compile_flags.txt", "-fsyntax-only", "-Wall", "-Wextra",
              "-Wconversion", "-Werror=return-type", driver]
    if subprocess.run(checks, cwd=ROOT).returncode:
        return 2
    with tempfile.TemporaryDirectory(prefix="devfs-") as tmp:
        exe = Path(tmp) / "check.exe"
        build = [clang, "-std=gnu99", "-Wall", "-Wextra", "-I", "fs/vfs/tests/host",
                 "-idirafter", "include", DRIVER / "host/check.c", driver,
                 "fs/vfs/tests/host/slab.c", *sorted((ROOT / "fs/vfs").glob("*.c")),
                 "drivers/device_number.c",
                 "drivers/core/driver.c", "drivers/core/device.c",
                 "drivers/core/bus.c", "drivers/core/class.c",
                 "drivers/char/core/char_registry.c",
                 "drivers/char/core/char_device.c", "drivers/char/core/char_io.c",
                 "fs/devfs/devfs.c",
                 "-o", exe]
        if subprocess.run(build, cwd=ROOT).returncode:
            return 2
        failures = 0
        for step in steps:
            print(f"[{step}] {CASES[step]}", flush=True)
            try:
                result = subprocess.run([exe, str(step)], timeout=5)
            except subprocess.TimeoutExpired:
                print("  超时，请检查循环的结束条件。")
                failures += 1
                continue
            if result.returncode:
                failures += 1
                print("  未通过", flush=True)
            else:
                print("  通过", flush=True)
        print(f"通过 {len(steps) - failures}/{len(steps)}")
        return int(failures != 0)


if __name__ == "__main__":
    if sys.platform == "win32" and not sys.stdout.isatty():
        sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
