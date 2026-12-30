#!/usr/bin/env python3
"""Stage pinned Linux executables only. Never copy accounts or CLI state."""

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

VERSIONS = {"codex": "0.180.0", "icarus": "1.16.11", "kimi": "2.11.1"}


def elf(path):
    with path.open("rb") as stream:
        return stream.read(4) == b"\x7fELF"


def resolve(name, path):
    source = Path(path or shutil.which(name) or name).resolve(strict=True)
    if name == "codex" and not elf(source):
        # npm launcher, pinned Linux x86-64 distribution.
        (source,) = source.parents[1].glob(
            "node_modules/@openai/*/vendor/x86_64-*/bin/codex"
        )
    if not elf(source):
        raise SystemExit(f"Expected standalone Linux executable for {name}")
    with tempfile.TemporaryDirectory() as home:
        version = (
            subprocess.check_output(
                [source, "--version"],
                cwd=home,
                env={"HOME": home, "PATH": "/usr/bin:/bin"},
                timeout=10,
                text=True,
            )
            .strip()
            .split()[-1]
        )
    if version != VERSIONS[name]:
        raise SystemExit(f"Expected {name} {VERSIONS[name]}, found {version}")
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--dest",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "data/cli-bin",
    )
    for name in VERSIONS:
        parser.add_argument("--" + name, type=Path)
    args = parser.parse_args()
    paths = {name: resolve(name, getattr(args, name)) for name in VERSIONS}
    args.dest.mkdir(exist_ok=True, parents=True)
    for name, path in paths.items():
        with tempfile.TemporaryDirectory(dir=args.dest) as temp:
            staged = Path(temp) / name
            shutil.copyfile(path, staged)
            staged.chmod(0o755)
            staged.replace(args.dest / name)
        print(f"Staged {name} {VERSIONS[name]}")


if __name__ == "__main__":
    main()
