"""Expose only Lee's current Wayland and audio sockets in the agent's read-only mount."""
import os
from pathlib import Path
import re
import stat

runtime = Path(os.environ["XDG_RUNTIME_DIR"])
target = runtime / "hive-desktop"
target.mkdir(mode=0o700, exist_ok=True)
info = target.lstat()
if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.getuid() or info.st_mode & 0o077:
    raise SystemExit("Unsafe desktop socket directory")

display = os.environ.get("WAYLAND_DISPLAY", "wayland-0")
if not re.fullmatch(r"wayland-[0-9]+", display):
    display = "wayland-0"

for name, source in [("wayland-0", display), ("pipewire-0", "pipewire-0"),
                     ("pulse-native", "pulse/native")]:
    src = runtime / source
    dst = target / name
    tmp = target / (name + ".new")
    try:
        info = src.lstat()
        if not stat.S_ISSOCK(info.st_mode) or info.st_uid != os.getuid():
            dst.unlink(missing_ok=True)
            continue
        if dst.exists() and dst.lstat().st_ino == info.st_ino:
            continue
        tmp.unlink(missing_ok=True)
        os.link(src, tmp, follow_symlinks=False)
        os.replace(tmp, dst)
    except FileNotFoundError:
        dst.unlink(missing_ok=True)
