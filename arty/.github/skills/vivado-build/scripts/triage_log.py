#!/usr/bin/env python3
"""Summarize a Vivado log for fast triage.

usage: triage_log.py [LOG] [--warnings] [--max N]

LOG defaults to the newest *.log in build/logs (Vivado's *.backup.log files are skipped).
Prints, in order:
  1. The Tcl error that aborted the run (with traceback) if any
  2. ERRORs and CRITICAL WARNINGs grouped by message ID with counts and the first message
  3. With --warnings: WARNINGs grouped the same way
  4. fpga.py markers ([fpga] lines), e.g. which IP/BD was being regenerated
Exit code: 1 if the log has ERRORs or a Tcl error, else 0.
"""
from __future__ import annotations

import argparse
import re
import sys
from collections import OrderedDict
from pathlib import Path

MSG = re.compile(r"^(ERROR|CRITICAL WARNING|WARNING): \[([^\]]+)\]\s*(.*)$")


def find_root() -> Path:
    for p in [Path.cwd(), *Path.cwd().parents, *Path(__file__).resolve().parents]:
        if (p / "fpga.py").exists():
            return p
    sys.exit("error: run from inside the repository")


def newest_log(root: Path) -> Path:
    logs = [p for p in (root / "build" / "logs").glob("*.log") if ".backup." not in p.name]
    if not logs:
        sys.exit("error: no logs in build/logs")
    return max(logs, key=lambda p: p.stat().st_mtime)


def tcl_error(lines: list[str]) -> list[str]:
    """Vivado prints an uncaught Tcl error followed by 'while executing' traceback lines."""
    for i, line in enumerate(lines):
        if line.strip() == "while executing":
            start = i - 1
            while start > 0 and not lines[start].strip():
                start -= 1
            # Walk back over the multi-line error message; stop at (and include) an ERROR line.
            while start > 0 and lines[start - 1].strip() and not MSG.match(lines[start]) \
                    and not lines[start - 1].startswith(("INFO:", "[fpga]", "WARNING:")):
                start -= 1
            end = i
            while end < len(lines) and not lines[end].startswith("INFO: [Common 17-206]"):
                end += 1
            return lines[start:min(end, start + 40)]
    return []


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log", nargs="?")
    ap.add_argument("--warnings", action="store_true", help="also list plain WARNINGs")
    ap.add_argument("--max", type=int, default=25, help="max groups per severity")
    a = ap.parse_args()

    log = Path(a.log) if a.log else newest_log(find_root())
    lines = log.read_text(errors="replace").splitlines()
    print(f"log: {log}")

    groups: dict[str, OrderedDict[str, list]] = {s: OrderedDict() for s in ("ERROR", "CRITICAL WARNING", "WARNING")}
    for n, line in enumerate(lines, 1):
        m = MSG.match(line)
        if m:
            sev, mid, text = m.groups()
            g = groups[sev].setdefault(mid, [0, n, text])
            g[0] += 1

    tb = tcl_error(lines)
    if tb:
        print("\n== Tcl error (run aborted) ==")
        print("\n".join("  " + l for l in tb))

    shown = ["ERROR", "CRITICAL WARNING"] + (["WARNING"] if a.warnings else [])
    for sev in shown:
        items = groups[sev]
        print(f"\n== {sev}: {sum(v[0] for v in items.values())} in {len(items)} ids ==")
        for mid, (count, n, text) in list(items.items())[: a.max]:
            print(f"  [{mid}] x{count}  (line {n})  {text[:220]}")
    if not a.warnings:
        print(f"\n(WARNING: {sum(v[0] for v in groups['WARNING'].values())} total; use --warnings to list)")

    marks = [l for l in lines if l.startswith("[fpga]") or l.startswith("WARNING: [fpga]")]
    if marks:
        print("\n== fpga.py progress ==")
        print("\n".join("  " + l for l in marks[-15:]))

    return 1 if (groups["ERROR"] or tb) else 0


if __name__ == "__main__":
    sys.exit(main())
