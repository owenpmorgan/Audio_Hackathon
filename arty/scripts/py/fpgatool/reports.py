"""Post-build report checks (timing, routing, utilization)."""
from __future__ import annotations

import json
import re
from pathlib import Path

UTIL_ROWS = {
    "lut": re.compile(r"^(Slice LUTs|CLB LUTs)\*?$"),
    "ff": re.compile(r"^(Slice Registers|CLB Registers)$"),
    "bram": re.compile(r"^Block RAM Tile$"),
    "dsp": re.compile(r"^DSPs$"),
}


def parse_utilization(path: Path) -> dict[str, float]:
    util: dict[str, float] = {}
    for line in path.read_text(errors="replace").splitlines():
        if not line.startswith("|"):
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        for key, rx in UTIL_ROWS.items():
            if key not in util and rx.match(cells[0]):
                try:
                    util[key] = float(cells[-1].lstrip("<"))
                except ValueError:
                    pass
    return util


def parse_unrouted(path: Path) -> int | None:
    if not path.exists():
        return None
    m = re.search(r"# of nets with routing errors\.*\s*:\s*(\d+)", path.read_text(errors="replace"))
    return int(m.group(1)) if m else None


def check(report_dir: Path, limits: dict) -> tuple[bool, list[str]]:
    """Return (ok, lines) describing the result of all checks."""
    lines: list[str] = []
    ok = True

    def result(passed: bool, msg: str, hard: bool = True):
        nonlocal ok
        tag = "PASS" if passed else ("FAIL" if hard else "WARN")
        ok &= passed or not hard
        lines.append(f"  [{tag}] {msg}")

    summary_path = report_dir / "summary.json"
    if not summary_path.exists():
        return False, [f"  [FAIL] no build reports in {report_dir} - run `fpga.py build` first"]
    summary = json.loads(summary_path.read_text())
    stage = summary["stage"]
    lines.append(f"  stage: {stage}")

    need_timing = limits.get("require_timing_met", True)
    for key, label in (("wns", "setup WNS"), ("whs", "hold WHS")):
        val = summary.get(key)
        if val is None:
            result(False, f"{label}: no constrained paths", hard=need_timing)
        else:
            result(val >= 0, f"{label} = {val:.3f} ns", hard=need_timing)

    prefix = "post_route" if stage == "route" else "post_synth"
    unrouted = parse_unrouted(report_dir / "post_route_status.rpt")
    if unrouted is not None:
        result(unrouted == 0, f"nets with routing errors = {unrouted}")

    util_rpt = report_dir / f"{prefix}_utilization.rpt"
    if util_rpt.exists():
        util = parse_utilization(util_rpt)
        for key in ("lut", "ff", "bram", "dsp"):
            if key in util:
                limit = float(limits.get(f"max_{key}_pct", 100.0))
                result(util[key] <= limit, f"{key.upper():4s} {util[key]:6.2f}% (limit {limit:.0f}%)")
    return ok, lines
