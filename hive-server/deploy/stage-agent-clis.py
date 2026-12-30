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
    # Codex can authenticate, list models and chat without its sibling host,
    # but cannot execute code-mode tools. Check the complete runtime before
    # replacing any file in an existing build context.
    codex = paths["codex"]
    helpers = {
        "codex-code-mode-host": codex.with_name("codex-code-mode-host"),
        "rg": codex.parent.parent / "codex-path" / "rg",
    }
    if not helpers["rg"].is_file():
        helpers["rg"] = codex.with_name("rg")
    for name, path in helpers.items():
        if not path.is_file() or not elf(path):
            raise SystemExit(f"Missing Codex companion {name}. Stage from the complete Codex Linux package.")
        subprocess.run([path, "--help"], check=True, timeout=10, stdout=subprocess.DEVNULL)
    paths.update(helpers)
    args.dest.mkdir(exist_ok=True, parents=True)
    for name, path in paths.items():
        with tempfile.TemporaryDirectory(dir=args.dest) as temp:
            staged = Path(temp) / name
            shutil.copyfile(path, staged)
            staged.chmod(0o755)
            staged.replace(args.dest / name)
        print(f"Staged {name} {VERSIONS.get(name, '(Codex companion)')}")


if __name__ == "__main__":
    main()
