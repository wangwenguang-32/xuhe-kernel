"""Run stat or fstat through the kernel dispatcher with simulated user pages."""
import argparse
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("call", nargs="?", choices=("stat", "fstat"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="xuhe-stat-") as tmp:
        exe = Path(tmp) / "test_stat.exe"
        # Select the kernel process.h even when the host SDK has its own.
        build = ["clang", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                 "-I", "fs/vfs/tests/host", "-idirafter", "include",
                 "-include", "include/process.h", "-include", "include/syscall.h",
                 "kernel/syscall/test_stat.c", "kernel/syscall/file_syscalls.c",
                 "kernel/syscall/syscall_table.c", "fs/vfs/tests/host/slab.c",
                 *sorted((ROOT / "fs/vfs").glob("*.c")),
                 "fs/ramfs/ramfs.c", "-o", exe]
        if subprocess.run(build, cwd=ROOT).returncode:
            return 2
        cmd = [exe, args.call] if args.call else [exe]
        return subprocess.run(cmd, timeout=5).returncode


if __name__ == "__main__":
    raise SystemExit(main())
