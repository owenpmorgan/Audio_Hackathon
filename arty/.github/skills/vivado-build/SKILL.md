---
name: vivado-build
description: Build and triage the Vivado non-project flow in this repository with fpga.py (synthesis, implementation, bitstream, XSA export, report checks, release builds). Use when asked to build or rebuild the FPGA, produce a .bit/.xsa, check timing/utilization, cut a release, or diagnose a failing Vivado run from its log.
---

# Vivado build and triage

All builds go through `./fpga.py` from the repository root. It generates `build/config.tcl` from
`project.toml` and runs `scripts/tcl/build.tcl` in Vivado batch mode (in-memory, non-project).

## Before running Vivado

- Vivado is found from `$VIVADO`, then from the `vivado_version` in `project.toml` under
  `/tools/Xilinx`, `/opt/Xilinx`, `C:/Xilinx` or `C:/AMD`, then from `PATH`. If the pinned
  version is not installed, set `VIVADO=/path/to/vivado`. A version-mismatch warning is
  expected in that case; do not "fix" it by editing `project.toml` unless asked.
- Vivado runs are slow (minutes for small designs, much longer for big ones). Run them with a
  long timeout or in the background, and do not start a second Vivado command that writes to
  `build/` while one is running.

## Commands

| Goal | Command |
|---|---|
| Quick syntax/elaboration + synth timing estimate | `./fpga.py build --to synth` |
| Place and route, no bitstream | `./fpga.py build --to impl` |
| Full bitstream (`build/out/<name>.bit`) | `./fpga.py build` |
| Bitstream + hardware handoff for Vitis | `./fpga.py build --xsa` (or `./fpga.py xsa`) |
| Fail the command on check violations | `./fpga.py build --strict` |
| Re-check reports of the last build | `./fpga.py check` |
| Release (requires clean git tree, strict checks) | `./fpga.py build --release --xsa` |

Choose the cheapest stage that answers the question: `--to synth` for RTL changes, a full
build only when the bitstream or post-route timing is needed.

## Outputs

- `build/logs/build.log`: full Vivado log (older runs are kept as `*.backup.log`)
- `build/reports/`: `post_synth_*` and `post_route_*` timing, utilization, DRC,
  methodology, power, clock utilization, IO, route status; `summary.json` (stage, WNS, WHS)
- `build/checkpoints/post_{synth,place,route}.dcp`
- `build/out/`: `<name>.bit`, optional `.xsa`/`.bin`/`.ltx`, `build_info.json` (git hash,
  dirty flag, timestamp)

## Triage a failure

1. Run the triage script; it defaults to the newest log in `build/logs`:
   ```sh
   python3 .github/skills/vivado-build/scripts/triage_log.py            # or pass a log path
   python3 .github/skills/vivado-build/scripts/triage_log.py --warnings # include WARNINGs
   ```
   It prints the Tcl traceback that aborted the run, ERROR and CRITICAL WARNING groups by
   message ID (with the first message and log line), and the last `[fpga]` progress lines,
   which tell you which IP or block design was being regenerated.
2. Open the log at the reported line with a ranged view for full context.
3. Fix the root cause in `src/`, `sim/`, `ip_repo/` or `project.toml`, never in `build/`.

Common causes:

| Symptom | Likely cause / fix |
|---|---|
| `[Synth 8-439] module 'x' not found` | File not matched by `[sources] hdl` globs, misspelled module, or IP/BD not created earlier in the log |
| Traceback through `fpga::create_ip` / `IP '...' not found in catalog` | Wrong VLNV, or a user core in `ip_repo/` that is not packaged (see the `vivado-user-ip` skill) |
| Traceback through `cr_bd_<name>` or `[BD 41-...]` | Block design script invalid or references a missing IP; see the `vivado-ip-bd-edit` skill |
| `[Vivado 12-584] No ports matched` (CRITICAL WARNING) | XDC references a port that is not on the top module; fix the XDC or the port name |
| `[Constraints 18-...]` clock overrides | Duplicate `create_clock` on a pin already constrained by an IP such as clk_wiz |
| `[Place 30-...]` / `[DRC ...]` IO errors | Missing `PACKAGE_PIN`/`IOSTANDARD` for a top-level port |
| Check FAIL on WNS/WHS | Timing problem; use the `vivado-timing-closure` skill |
| Check FAIL on utilization | Design too large for `[check]` limits; report the numbers rather than raising the limits silently |

Treat new CRITICAL WARNINGs as bugs even when the build succeeds. Mention any that remain in
your summary.

## Report checks

`fpga.py check` reads `build/reports/summary.json` and the reports. It checks:

- setup WNS ≥ 0 and hold WHS ≥ 0 (a hard failure when `[check] require_timing_met = true`)
- no routing errors
- LUT, FF, BRAM and DSP utilization within the `[check]` percentage limits

A plain `build` prints failures but exits 0. `--strict`, `--release` and `check` exit 1.

## Release procedure

1. `git status` is clean and the change is committed.
2. `./fpga.py sim` (and any other testbenches) pass.
3. `./fpga.py build --release --xsa` succeeds.
4. Report the git hash from `build/out/build_info.json`, WNS/WHS, and utilization. Hand over
   `build/out/<name>.bit` and `.xsa`. Tagging and publishing are up to the user.
