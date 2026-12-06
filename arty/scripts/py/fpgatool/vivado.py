"""Locate and run Vivado in batch/GUI mode."""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
from pathlib import Path

SEARCH_ROOTS = ["/tools/Xilinx", "/opt/Xilinx", "C:/Xilinx", "C:/AMD"]


def find_vivado(version: str) -> str:
    """$VIVADO, then the expected version in standard install locations, then PATH."""
    env = os.environ.get("VIVADO")
    if env:
        return env
    exe = "vivado.bat" if os.name == "nt" else "vivado"
    if version:
        for root in SEARCH_ROOTS:
            # <= 2024.2: <root>/Vivado/<ver>/bin, >= 2025.1: <root>/<ver>/Vivado/bin
            for cand in (Path(root, "Vivado", version, "bin", exe), Path(root, version, "Vivado", "bin", exe)):
                if cand.exists():
                    return str(cand)
    on_path = shutil.which(exe)
    if on_path:
        return on_path
    raise SystemExit("error: vivado not found (set $VIVADO, source settings64.sh, or install the expected version)")


def run(vivado: str, script: Path, config_tcl: Path, args: list[str], log_dir: Path, tag: str,
        gui: bool = False, cwd: Path | None = None) -> None:
    log_dir.mkdir(parents=True, exist_ok=True)
    cmd = [
        vivado,
        "-mode", "gui" if gui else "batch",
        "-notrace",
        "-log", str(log_dir / f"{tag}.log"),
        "-journal", str(log_dir / f"{tag}.jou"),
        "-source", str(script),
        "-tclargs", str(config_tcl), *map(str, args),
    ]
    print("+ " + " ".join(cmd), flush=True)
    rc = subprocess.call(cmd, cwd=cwd or log_dir)
    if rc != 0:
        sys.exit(f"error: vivado exited with code {rc} (log: {log_dir / (tag + '.log')})")
