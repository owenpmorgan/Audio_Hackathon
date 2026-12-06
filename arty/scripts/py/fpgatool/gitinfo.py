"""Git / build metadata stamped into the design."""
from __future__ import annotations

import subprocess
import time
from pathlib import Path


def _git(root: Path, *args: str) -> str | None:
    try:
        return subprocess.check_output(["git", *args], cwd=root, stderr=subprocess.DEVNULL, text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return None


def build_info(root: Path) -> dict:
    full = _git(root, "rev-parse", "HEAD")
    dirty = bool(_git(root, "status", "--porcelain", "--untracked-files=no")) if full else False
    epoch = int(time.time())
    return {
        "git_hash": full or "nogit",
        "git_hash32": int(full[:8], 16) if full else 0,
        "git_dirty": dirty,
        "build_timestamp": epoch,
        "build_time": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(epoch)),
    }


def generics(info: dict) -> dict:
    """Top-level generics injected into synthesis (declare them on the top module to use them)."""
    return {
        "BUILD_GIT_HASH": f"32'h{info['git_hash32']:08X}",
        "BUILD_GIT_DIRTY": f"1'b{int(info['git_dirty'])}",
        "BUILD_TIMESTAMP": f"32'd{info['build_timestamp']}",
    }
