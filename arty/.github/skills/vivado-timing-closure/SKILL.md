---
name: vivado-timing-closure
description: Diagnose and fix Vivado timing failures (negative setup WNS or hold WHS, unconstrained paths, clock-domain crossings) in this fpga.py repository using checkpoints from the last build. Use when fpga.py check reports a timing FAIL, when asked why a design misses timing, or when adding constraints for new clocks or I/O.
---

# Timing closure

Work from evidence in the routed checkpoint. Change one thing at a time and rebuild to measure.

## 1. Get the facts

```sh
./fpga.py check                                    # WNS/WHS of the last build
./fpga.py tcl .github/skills/vivado-timing-closure/scripts/timing_debug.tcl \
    --dcp build/checkpoints/post_route.dcp -- 10   # 10 worst paths per type
```

Use `post_synth.dcp` for a fast estimate after `./fpga.py build --to synth`. Synthesis timing
leaves out routing, so treat it as optimistic.

The script prints the worst setup and hold paths: slack, logic levels, % of delay in routing,
clocks, start and end points. It also writes these files to `build/reports/debug/`:

| File | Use |
|---|---|
| `check_timing.rpt` | Unconstrained endpoints, missing input/output delays, generated clocks without sources, combinational loops |
| `clocks.rpt` | Every clock, its period and source |
| `clock_interaction.rpt` | Which clock pairs have timed paths and whether they are safely timed |
| `cdc.rpt` | Clock-domain crossings, with synchronizer recognition |
| `worst_setup_paths.rpt` / `worst_hold_paths.rpt` | Full path detail with cell and net delays |
| `logic_levels.rpt` | Logic-level distribution per clock group |
| `high_fanout.rpt`, `exceptions.rpt` | Fanout hot spots, and every false path or multicycle in effect |

You can write your own query scripts in the same way. `./fpga.py tcl my.tcl --dcp <dcp> -- args`
runs any Tcl with the checkpoint open. `fpga::get <key>` reads project config.

## 2. Classify and fix

| Evidence | Fix |
|---|---|
| Endpoints in `check_timing` with no clock, or missing I/O delays | Add `create_clock` / `set_input_delay` / `set_output_delay` to `src/constraints/*.xdc`. Don't add a clock on a pin that an IP such as clk_wiz already constrains |
| Failing path between unrelated or asynchronous clocks | Real CDC. Add a synchronizer in RTL (2-FF with `ASYNC_REG`, `xpm_cdc_*`, or an async FIFO), then constrain it with `set_max_delay -datapath_only` or `set_clock_groups -asynchronous` |
| Many logic levels and a low route% | Too much logic per cycle. Pipeline, retime, or restructure the RTL |
| Few logic levels and a high route% (> ~60%) | Placement or fanout problem. Replicate high-fanout registers (`MAX_FANOUT`), try `place_directive`/`route_directive` (`Explore`, `ExtraTimingOpt`), keep `phys_opt = true` |
| Hold violations | Usually a clocking or constraint problem (skewed clocks, wrong generated clock, bad multicycle without `-hold`). Find the cause before touching RTL |
| One path legitimately needs more than one cycle | `set_multicycle_path -setup N` plus a matching `-hold N-1`, but only when the RTL guarantees it (for example a clock enable) |

Directives live in `project.toml` `[build]` (`synth_directive`, `opt_directive`,
`place_directive`, `route_directive`, `phys_opt`). Changing them is cheap. RTL changes are
more reliable.

## 3. Rules

- Never add `set_false_path` or `set_clock_groups` just to make a report pass. Every
  exception needs a reason, written as an XDC comment, that holds for the hardware.
- Re-run the relevant simulation after any RTL change made for timing (`./fpga.py sim`).
- Do not lower `[check]` thresholds or set `require_timing_met = false` unless the user asks.
- Report before and after numbers (WNS, WHS, and the failing endpoint) in your summary.
