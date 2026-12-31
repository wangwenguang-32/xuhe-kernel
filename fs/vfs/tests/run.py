"""Run VFS regression tests or select a single suite, including the sync task."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[2]


def registry(sync=False):
    with tempfile.TemporaryDirectory(prefix="xuhe-registry-") as tmp:
        exe = Path(tmp) / "test_registry.exe"
        subprocess.run(["clang", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                        "-I", TESTS / "host", "-idirafter", "include",
                        TESTS / "test_registry.c", TESTS / "host/slab.c",
                        *sorted(TESTS.parent.glob("*.c")), "fs/ramfs/ramfs.c",
                        "-o", exe], cwd=ROOT, check=True)
        if sync:
            raise SystemExit(subprocess.run([exe, "sync"], timeout=5).returncode)
        subprocess.run([exe], timeout=5, check=True)
        print("VFS registry: types, superblocks and mount protection passed", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", nargs="?", choices=("registry", "devices", "open", "sync"))
    suite = parser.parse_args().suite
    if suite in (None, "registry", "sync"):
        registry(sync=suite == "sync")
    for name in ("devices", "open"):
        if suite in (None, name):
            subprocess.run([sys.executable, "-B", TESTS / f"test_{name}.py"],
                           cwd=ROOT, check=True)
