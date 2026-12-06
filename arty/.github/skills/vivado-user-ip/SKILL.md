---
name: vivado-user-ip
description: Create, package, version and update custom user IP cores in ip_repo/ for this fpga.py repository (fpga.py package-ip, package.tcl hooks, ipx commands) and propagate new core versions into block designs. Use when asked to turn RTL into a reusable IP-XACT core, change an existing ip_repo core's ports, parameters or interfaces, or fix packaging warnings.
---

# User IP cores (`ip_repo/`)

Each core lives in `ip_repo/<core>/`:

```
hdl/            RTL; the top module/entity must be named <core>
package.tcl     optional hook: every manual packaging customization (committed)
component.xml   generated IP-XACT (committed so the core works without repackaging)
xgui/           generated GUI script (committed)
```

`ip_repo` is on the IP catalog path for builds, projects and simulations, so a packaged core
can be used in block designs (`user.org:user:<core>:<version>`) or as standalone IP through
`src/ip/*.tcl`.

## Create or update a core

1. Write or change the RTL in `ip_repo/<core>/hdl/`. Verilog parameters become IP parameters
   (`CONFIG.<PARAM>`). Ports are grouped into interfaces by name inference: `clk`/`*_clk`,
   `rst`/`*_resetn`, `s_axi_*`, `m_axis_*`, and so on. Use the standard AXI port names to get
   AXI interfaces automatically.
2. Put every customization that inference can't produce in `ip_repo/<core>/package.tcl`. It
   runs after `ipx::infer_core` with `$core` set. Examples: reset polarity, `ASSOCIATED_BUSIF`
   and `ASSOCIATED_RESET`, parameter ranges and widgets, display names, supported families.
   `component.xml` is deleted and regenerated on every packaging run, so manual GUI edits
   to it are lost. See `ip_repo/pwm_gen/package.tcl` for the pattern.
3. Package the core:
   ```sh
   ./fpga.py package-ip <core> [--vendor user.org --library user --version 1.0]
   ```
   Then check warnings: `python3 .github/skills/vivado-build/scripts/triage_log.py --warnings build/logs/package_<core>.log`.
   Fix interface-association warnings (`[IP_Flow 19-5661]`, `[IP_Flow 19-11770]`) in
   `package.tcl` when they matter for BD connection automation.
4. Verify that the catalog sees it:
   `./fpga.py tcl .github/skills/vivado-ip-bd-edit/scripts/ip_info.tcl -- user.org:user:<core>:<ver> --all --template`.
5. Unit-test the RTL directly with a testbench in `sim/tb/`. The core's HDL is not in
   `[sources] hdl`, so add `ip_repo/<core>/hdl/**/*` to `[sim] sources` in `project.toml`
   for a standalone unit test, or test it through the design that uses it.

## Versioning and propagation to block designs

- Ports, parameters or behavior changed in a way users must notice: bump `--version` (1.0 → 1.1;
  2.0 for breaking changes). Pass the same `--version` every time you repackage.
- If the version changed, update the cells that use the core in a `--project` script,
  `upgrade_bd_cells [get_bd_cells -hier -filter {VLNV =~ "user.org:user:<core>:*"}]` (see the
  `vivado-ip-bd-edit` skill, "Block designs" method B), then run `./fpga.py export`. The
  BD script then references the new VLNV.
- If the version did not change, `./fpga.py project --force` (after the sync guard) picks up
  the repackaged core. Builds always do.
- Rebuild and resimulate everything that uses the core.

## Rules

- Commit `hdl/`, `package.tcl`, `component.xml` and `xgui/`. Never commit `*.xpr`, `*.cache`
  or `*.hw` inside `ip_repo` (they are gitignored).
- Don't edit `component.xml` by hand. Change the RTL or `package.tcl` and repackage.
