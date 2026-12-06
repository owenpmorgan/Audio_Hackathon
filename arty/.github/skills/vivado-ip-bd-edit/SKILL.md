---
name: vivado-ip-bd-edit
description: Add, configure, inspect or remove Xilinx IP (src/ip/*.tcl) and IP Integrator block designs (src/bd/*.tcl) in this fpga.py repository without the Vivado GUI, including IP catalog search, parameter validation, instantiation templates, batch block-design edits and Vivado/IP version upgrades. Use when a task involves clk_wiz, FIFOs, BRAM, AXI or any catalog IP, or changes to a block design.
---

# Editing IP and block designs as code

The source of truth is text:

- `src/ip/<name>.tcl` holds one customized IP: `fpga::create_ip <vlnv> <name> [dict create CONFIG.X v ...]`.
  Only non-default (USER) values are stored. The HDL module name equals `<name>`.
- `src/bd/<name>.tcl` holds one block design as a `cr_bd_<name>` proc written by
  `write_bd_tcl -no_project_wrapper`. HDL instantiates it as `<name>_wrapper`, whose ports are
  the BD's external ports.

`build/proj` is a disposable Vivado project generated from these files. `./fpga.py export`
writes the project state back into `src/ip` and `src/bd`.

## Sync guard (do this first)

If `build/proj/<name>.xpr` exists, the user may have GUI edits in it that were never exported.
Before you edit `src/ip` or `src/bd`:

1. Run `./fpga.py export`, then `git diff -- src/ip src/bd` (or compare with your expectation if
   there is no git).
2. If export changed files you didn't expect, stop and tell the user. Those are their unexported
   edits. Don't overwrite or revert them.
3. Only then edit. Use `./fpga.py project --force` only after this check; `--force` discards the
   project.

## Helpers

All run through `./fpga.py tcl` (an in-memory project with the configured part and `ip_repo`).
Output goes to stdout and `build/logs/tcl_<script>.log`.

```sh
H=.github/skills/vivado-ip-bd-edit/scripts
# Find IP in the catalog (Xilinx + ip_repo)
./fpga.py tcl $H/ip_search.tcl -- "*fifo*" "*clocking*"
# Show the configuration: USER values, DERIVED values (e.g. MMCM dividers, achieved jitter), allowed values
./fpga.py tcl $H/ip_info.tcl -- xilinx.com:ip:clk_wiz:6.0 CLKOUT1_REQUESTED_OUT_FREQ=125 --name clk_wiz_1 --template
# Try changes on top of an existing IP script without touching it
./fpga.py tcl $H/ip_info.tcl -- src/ip/clk_wiz_0.tcl CLKOUT2_USED=true CLKOUT2_REQUESTED_OUT_FREQ=200 --grep "*CLKOUT*"
```

`ip_info.tcl` exits non-zero when Vivado rejects a value. The log shows the validation error
with the legal range (for example `[IP_Flow 19-3460] ... valid freq in range (4.687 - 800.000)`).
`--template` prints the Verilog and VHDL instantiation templates, so you know the exact port
list before writing HDL.

## Standalone IP

**Add:**
1. Search the catalog for the VLNV.
2. Validate the configuration with `ip_info.tcl ... --name <name> --template`.
3. Write `src/ip/<name>.tcl`, or run `./fpga.py new-ip <vlnv> <name>` and fill in the dict.
   Include only the parameters you set (USER). Never copy DERIVED values in.
4. Instantiate `<name>` in `src/hdl` using the template's ports.
5. Run `./fpga.py build --to synth` (and `./fpga.py sim` if a testbench covers it).

**Modify:** edit the dict in `src/ip/<name>.tcl`. Check it with
`ip_info.tcl -- src/ip/<name>.tcl` first, because the output also shows whether port widths
changed through `--template`.

**Remove:** delete the script and its HDL instances.

Clock IP: a clk_wiz constrains its own input clock, so don't add a second `create_clock` on
that pin. Any HDL that relies on a clock frequency must match the achieved frequency, not
just the requested one.

## Block designs

Pick the lightest method that fits.

**A. Small edits (a CONFIG value, a connection, a port): edit the text, then normalize.**
1. Edit `src/bd/<name>.tcl` directly. The `create_bd_cell`, `set_property`, `connect_bd_net`
   and `create_bd_port` commands inside `cr_bd_<name>` are ordinary Tcl.
2. Normalize and validate:
   ```sh
   ./fpga.py project --force && ./fpga.py export
   ```
   The project build sources your script and runs `validate_bd_design`. A Tcl or validation
   error fails the command (triage with the `vivado-build` skill). Export then rewrites the file
   in canonical form, so the committed diff matches what the GUI would produce.

**B. Larger edits: a Tcl script applied to the project.**
```tcl
# /tmp/bd_edit.tcl
open_bd_design [get_files sys_bd.bd]
set gpio [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_gpio:2.0 axi_gpio_0]
set_property -dict {CONFIG.C_GPIO_WIDTH 4 CONFIG.C_ALL_OUTPUTS 1} $gpio
connect_bd_net [get_bd_ports clk] [get_bd_pins axi_gpio_0/s_axi_aclk]
# apply_bd_automation / assign_bd_address as needed
validate_bd_design
save_bd_design
close_bd_design [current_bd_design]
```
```sh
./fpga.py project            # only if build/proj does not exist (see the sync guard)
./fpga.py tcl /tmp/bd_edit.tcl --project
./fpga.py export
```
Keep edit scripts outside `src/`. Export output is the artifact you commit.

**New block design:** create it in a `--project` script (`create_bd_design <name>`, then cells,
ports and so on, `validate_bd_design`, `save_bd_design`) and run `./fpga.py export`. Export
writes `src/bd/<name>.tcl`. Then instantiate `<name>_wrapper` in HDL. Export doesn't add
wrapper files to the project, so recreate it with `./fpga.py project --force` before opening
the GUI.

**Remove a block design:** delete `src/bd/<name>.tcl` and its HDL instance. Or remove it from
the project and run `./fpga.py export --prune`.

## Vivado or IP version upgrade

1. Change `vivado_version` in `project.toml` and run under the new Vivado.
2. `./fpga.py project --force`. `fpga::create_ip` falls back to the newest IP version, with a
   warning. BD scripts check the VLNVs they use.
3. Upgrade inside the project:
   ```tcl
   # /tmp/upgrade.tcl
   upgrade_ip [get_ips -exclude_bd_ips]
   foreach bd [get_files -filter {FILE_TYPE == "Block Designs"}] {
       open_bd_design $bd
       upgrade_bd_cells [get_bd_cells -hier -filter {TYPE == ip}]
       validate_bd_design; save_bd_design; close_bd_design [current_bd_design]
   }
   ```
   Run it with `./fpga.py tcl /tmp/upgrade.tcl --project`, then `./fpga.py export`.
4. Review the diff. Expect VLNV bumps and some changed parameter names. Then build and simulate.

## Don'ts

- Don't edit `build/` or commit `.xci`/`.bd` files. They are regenerated.
- Don't hand-add parameters that export would not store (DERIVED or defaults). Export would
  drop them, so the diff would be noise.
- Don't use the generic `fpga.py tcl` memory context to create block designs. Use `--project`.
