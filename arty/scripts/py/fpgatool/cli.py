"""Command-line interface for the Vivado non-project template."""
from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
from pathlib import Path

from . import config as cfgmod
from . import gitinfo, reports, vivado

ROOT = Path(__file__).resolve().parents[3]
TCL = ROOT / "scripts" / "tcl"


class Ctx:
    def __init__(self, args):
        self.args = args
        self.cfg = cfgmod.load(ROOT)
        self.vivado = vivado.find_vivado(self.cfg.vivado_version)
        self.logs = self.cfg.build_dir / "logs"

    @property
    def proj_dir(self) -> Path:
        return self.cfg.build_dir / "proj"

    @property
    def xpr(self) -> Path:
        return self.proj_dir / f"{self.cfg.name}.xpr"

    def config(self, **extra) -> Path:
        extra.setdefault("strict_version", getattr(self.args, "strict_version", False))
        return cfgmod.write_tcl_config(self.cfg, extra)

    def run(self, script: str, args: list, tag: str, gui: bool = False, **extra) -> None:
        vivado.run(self.vivado, TCL / script, self.config(**extra), args, self.logs, tag, gui=gui)


# --------------------------------------------------------------------------- commands
def cmd_build(ctx: Ctx) -> int:
    a = ctx.args
    info = gitinfo.build_info(ROOT)
    if a.release and (info["git_hash"] == "nogit" or info["git_dirty"]):
        sys.exit("error: --release requires a git repository with no uncommitted changes")
    generics = dict(ctx.cfg.section("build").get("generics", {}))
    generics.update(gitinfo.generics(info))
    write_xsa = a.xsa or ctx.cfg.section("build").get("write_xsa", False)
    ctx.run("build.tcl", [a.to, int(write_xsa)], "build", generics=generics, git_hash32=info["git_hash32"])

    out = ctx.cfg.build_dir / "out"
    out.mkdir(parents=True, exist_ok=True)
    (out / "build_info.json").write_text(json.dumps({**info, "stage": a.to}, indent=2) + "\n")
    print(f"[fpga] build info: {info['git_hash'][:12]}{' (dirty)' if info['git_dirty'] else ''} @ {info['build_time']}")
    if a.to == "synth":
        return 0
    return _check(ctx, strict=a.release or a.strict)


def cmd_check(ctx: Ctx) -> int:
    return _check(ctx, strict=True)


def _check(ctx: Ctx, strict: bool) -> int:
    ok, lines = reports.check(ctx.cfg.build_dir / "reports", ctx.cfg.section("check"))
    print("[fpga] report check:")
    print("\n".join(lines))
    if ok:
        print("[fpga] checks passed")
        return 0
    print("[fpga] checks FAILED" + ("" if strict else " (not fatal; use --strict or `fpga.py check`)"))
    return 1 if strict else 0


def cmd_project(ctx: Ctx) -> int:
    a = ctx.args
    if ctx.xpr.exists() and not a.force:
        sys.exit(f"error: {ctx.xpr} exists and may hold unexported edits. "
                 "Run `fpga.py export` first, then re-run with --force.")
    shutil.rmtree(ctx.proj_dir, ignore_errors=True)
    ctx.run("create_project.tcl", [ctx.proj_dir], "project")
    return 0


def cmd_gui(ctx: Ctx) -> int:
    if ctx.args.force or not ctx.xpr.exists():
        ctx.args.force = True
        cmd_project(ctx)
    else:
        print(f"[fpga] opening existing project {ctx.xpr} (use --force to recreate from src/)")
    vivado.run(ctx.vivado, TCL / "open_project.tcl", ctx.config(), [ctx.xpr], ctx.logs, "gui", gui=True)
    print("[fpga] remember: `fpga.py export` to write BD/IP changes back to src/")
    return 0


def cmd_export(ctx: Ctx) -> int:
    if not ctx.xpr.exists():
        sys.exit(f"error: no project at {ctx.xpr}; run `fpga.py gui` first")
    src = ctx.cfg.section("sources")
    bd_dir = ROOT / Path(src.get("bd", ["src/bd/*.tcl"])[0]).parent
    ip_dir = ROOT / Path(src.get("ip", ["src/ip/*.tcl"])[0]).parent
    ctx.run("export.tcl", [ctx.xpr, bd_dir, ip_dir, int(ctx.args.prune)], "export")
    print("[fpga] review with `git diff src/` and commit")
    return 0


def cmd_new_ip(ctx: Ctx) -> int:
    a = ctx.args
    if len(a.vlnv.split(":")) != 4:
        sys.exit("error: VLNV must look like xilinx.com:ip:clk_wiz:6.0")
    if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", a.name):
        sys.exit("error: IP name must be a valid HDL identifier")
    dst = ROOT / "src" / "ip" / f"{a.name}.tcl"
    if dst.exists():
        sys.exit(f"error: {dst} already exists")
    dst.write_text(
        f"# IP: {a.name}\n# Fill in CONFIG values, or customize in `fpga.py gui` and run `fpga.py export`.\n\n"
        f"fpga::create_ip {a.vlnv} {a.name} [dict create \\\n]\n"
    )
    print(f"[fpga] created {dst}")
    return 0


def cmd_sim(ctx: Ctx) -> int:
    a = ctx.args
    sim = ctx.cfg.section("sim")
    tb = a.tb or sim.get("top")
    if not tb:
        sys.exit("error: no testbench given and [sim] top not set")
    sources = ctx.cfg.hdl(sim.get("sources", [])) + ctx.cfg.hdl(ctx.cfg.section("sources").get("hdl", []))
    decl = re.compile(rf"^\s*(module\s+{re.escape(tb)}\b|entity\s+{re.escape(tb)}\s+is\b)", re.M | re.I)
    if not any(decl.search(p.read_text(errors="replace")) for _, p in sources):
        sys.exit(f"error: testbench '{tb}' not found in [sim] sources")
    proj = ctx.cfg.build_dir / "sim" / tb
    shutil.rmtree(proj, ignore_errors=True)
    runtime = a.runtime or sim.get("runtime", "all")
    ctx.run("sim.tcl", [proj, tb, runtime, int(a.gui)], f"sim_{tb}", gui=a.gui)
    if a.gui:
        return 0
    log = (ctx.logs / f"sim_{tb}.log").read_text(errors="replace")
    simlog = next(proj.glob("*.sim/sim_1/behav/xsim/simulate.log"), None)
    text = log + (simlog.read_text(errors="replace") if simlog else "")
    failed = re.search(r"^(Error:|Fatal:|FATAL_ERROR|.*TEST FAILED)", text, re.M)
    passed = "TEST PASSED" in text
    if failed or not passed:
        print(f"[fpga] simulation {tb}: FAILED" + (f" ({failed.group(0).strip()})" if failed else " (no 'TEST PASSED')"))
        return 1
    print(f"[fpga] simulation {tb}: PASSED")
    return 0


def cmd_package_ip(ctx: Ctx) -> int:
    a = ctx.args
    core = ROOT / "ip_repo" / a.name
    if not (core / "hdl").is_dir():
        sys.exit(f"error: {core}/hdl not found")
    ctx.run("package_ip.tcl", [core, a.vendor, a.library, a.version], f"package_{a.name}")
    return 0


def cmd_tcl(ctx: Ctx) -> int:
    a = ctx.args
    script = Path(a.script).resolve()
    if not script.is_file():
        sys.exit(f"error: {script} not found")
    if a.project:
        if not ctx.xpr.exists():
            sys.exit(f"error: no project at {ctx.xpr}; run `fpga.py project` first")
        context, target = "project", ctx.xpr
    elif a.dcp:
        target = Path(a.dcp).resolve()
        if not target.is_file():
            sys.exit(f"error: checkpoint {target} not found; run `fpga.py build` first")
        context = "dcp"
    else:
        context, target = "memory", "-"
    ctx.run("run_tcl.tcl", [context, target, script, *[x for i, x in enumerate(a.args) if i or x != "--"]],
            f"tcl_{script.stem}", caller_cwd=Path.cwd())
    print(f"[fpga] log: {ctx.logs / f'tcl_{script.stem}.log'}")
    return 0


def cmd_clean(ctx: Ctx) -> int:
    keep = ctx.cfg.build_dir / "ip_cache"
    if ctx.xpr.exists() and not ctx.args.all:
        print(f"[fpga] keeping {ctx.proj_dir} (may hold unexported edits; use --all)")
    for p in ctx.cfg.build_dir.glob("*") if ctx.cfg.build_dir.exists() else []:
        if (p == keep or p == ctx.proj_dir) and not ctx.args.all:
            continue
        shutil.rmtree(p) if p.is_dir() else p.unlink()
    print("[fpga] cleaned build/")
    return 0


# --------------------------------------------------------------------------- argparse
def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(prog="fpga.py", description="Vivado non-project build/edit flow")
    p.add_argument("--strict-version", action="store_true", help="fail if Vivado version != project.toml")
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("build", help="non-project build from src/")
    s.add_argument("--to", choices=["synth", "impl", "bit"], default="bit")
    s.add_argument("--xsa", action="store_true", help="also export build/out/<name>.xsa")
    s.add_argument("--strict", action="store_true", help="fail on report check violations")
    s.add_argument("--release", action="store_true", help="require clean git tree + strict checks")
    s.set_defaults(func=cmd_build)

    s = sub.add_parser("xsa", help="full build + hardware export for Vitis (= build --xsa)")
    s.set_defaults(func=cmd_build, to="bit", xsa=True, strict=False, release=False)

    s = sub.add_parser("check", help="check timing/routing/utilization of last build")
    s.set_defaults(func=cmd_check)

    s = sub.add_parser("project", help="create disposable GUI project in build/proj")
    s.add_argument("--force", action="store_true", help="overwrite an existing project")
    s.set_defaults(func=cmd_project)

    s = sub.add_parser("gui", help="open (creating if needed) the disposable project in the GUI")
    s.add_argument("--force", action="store_true", help="recreate project from src/ first")
    s.set_defaults(func=cmd_gui)

    s = sub.add_parser("export", help="write BDs/IP from build/proj back to src/bd, src/ip")
    s.add_argument("--prune", action="store_true", help="delete scripts of BDs/IP removed from the project")
    s.set_defaults(func=cmd_export)

    s = sub.add_parser("new-ip", help="scaffold src/ip/<name>.tcl")
    s.add_argument("vlnv")
    s.add_argument("name")
    s.set_defaults(func=cmd_new_ip)

    s = sub.add_parser("sim", help="xsim behavioral simulation")
    s.add_argument("tb", nargs="?", help="testbench top (default: [sim] top)")
    s.add_argument("--runtime", help='e.g. "100us" (default: [sim] runtime)')
    s.add_argument("--gui", action="store_true")
    s.set_defaults(func=cmd_sim)

    s = sub.add_parser("package-ip", help="package ip_repo/<name> from its HDL")
    s.add_argument("name")
    s.add_argument("--vendor", default="user.org")
    s.add_argument("--library", default="user")
    s.add_argument("--version", default="1.0")
    s.set_defaults(func=cmd_package_ip)

    s = sub.add_parser("tcl", help="run a Tcl script in an in-memory project, the GUI project, or a checkpoint")
    s.add_argument("script")
    where = s.add_mutually_exclusive_group()
    where.add_argument("--project", action="store_true", help="open build/proj (to edit BDs/IP, then export)")
    where.add_argument("--dcp", metavar="FILE", help="open a checkpoint, e.g. build/checkpoints/post_route.dcp")
    s.add_argument("args", nargs="*", help="arguments passed to the script as $::argv (put them after --)")
    s.set_defaults(func=cmd_tcl)

    s = sub.add_parser("clean", help="remove build outputs (keeps ip_cache and GUI project)")
    s.add_argument("--all", action="store_true", help="also remove ip_cache and the GUI project")
    s.set_defaults(func=cmd_clean)

    args = p.parse_args(argv)
    return args.func(Ctx(args))
