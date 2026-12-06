# Agent guide

This repository is a Vivado **non-project** FPGA template. Everything goes through
`./fpga.py` (see [README.md](README.md)). These rules apply to every agent working here.

## Source of truth

| Path | Contents | Edited by |
|---|---|---|
| `project.toml` | part, top, file globs, build/sim/check settings | humans and agents |
| `src/hdl/`, `src/constraints/` | RTL, XDC | humans and agents |
| `src/ip/*.tcl` | one customized Xilinx IP each (USER `CONFIG.*` only) | `fpga.py export`; agents with care (skill `vivado-ip-bd-edit`) |
| `src/bd/*.tcl` | one block design each (`cr_bd_<name>`) | `fpga.py export`; agents with care (skill `vivado-ip-bd-edit`) |
| `ip_repo/<core>/` | user IP: `hdl/`, `package.tcl`, generated `component.xml`/`xgui/` | `fpga.py package-ip` |
| `sim/tb/` | self-checking testbenches (`TEST PASSED` contract) | humans and agents |
| `build/` | **everything generated; never edit, never commit** | the tools |

## Rules

1. Use `./fpga.py` commands, not ad-hoc Vivado invocations. For custom queries or edits, run
   Tcl with `./fpga.py tcl <script> [--project | --dcp <file>] -- args`.
2. Before editing `src/ip` or `src/bd`, protect the user's unexported GUI work: if
   `build/proj/*.xpr` exists, run `./fpga.py export` and inspect the diff first.
3. Vivado is slow and writes into `build/`. Run one Vivado command at a time, with long
   timeouts. Prefer the cheapest stage: `build --to synth` before a full build.
4. If the pinned `vivado_version` is not installed, set `VIVADO=/path/to/bin/vivado`. Expect a
   version warning; don't change `project.toml` to silence it.
5. Every behavior change needs a self-checking testbench run (`./fpga.py sim`). Every
   implementation-relevant change needs at least `./fpga.py build --to synth`.
6. Never weaken verification to get a pass. That means no unjustified `set_false_path`,
   `set_clock_groups` or `set_msg_config`, no lowered `[check]` limits, and no loosened
   testbench checks.
7. Triage failures with `python3 .github/skills/vivado-build/scripts/triage_log.py`.

## Skills (`.github/skills/`)

| Skill | Use for |
|---|---|
| `vivado-build` | build/check/xsa/release, log triage |
| `vivado-sim` | testbenches and xsim |
| `vivado-ip-bd-edit` | Xilinx IP and block designs as code, catalog search, IP parameter validation, upgrades |
| `vivado-user-ip` | packaging and versioning cores in `ip_repo/` |
| `vivado-timing-closure` | timing analysis from checkpoints, constraints, fixes |

## Agents (`.github/agents/`)

| Agent | Role |
|---|---|
| `fpga-developer` | implements features end to end; can delegate to the others |
| `fpga-verifier` | writes and runs testbenches (edits `sim/` only) |
| `fpga-debugger` | root-causes and fixes failing builds, simulations and timing |
| `fpga-reviewer` | read-only review of a change before commit |
