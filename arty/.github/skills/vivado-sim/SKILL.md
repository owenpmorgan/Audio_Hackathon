---
name: vivado-sim
description: Write and run self-checking xsim testbenches for this fpga.py repository (fpga.py sim), including designs that use Xilinx IP and block designs, and debug compile, elaboration or functional failures. Use when asked to verify RTL behavior, add or fix a testbench, or when a simulation fails.
---

# Simulation with xsim

`./fpga.py sim [tb]` builds a throwaway project in `build/sim/<tb>/` from the same sources as
the build. It includes IP and BD simulation models, so testbenches can instantiate `top` or any
submodule. The default testbench is `[sim] top` in `project.toml`. Testbench files come from
`[sim] sources` (default `sim/tb/**/*`).

## Pass/fail contract

The command exits 0 only if the output contains `TEST PASSED` and no `Error:`, `Fatal:`,
`FATAL_ERROR` or `TEST FAILED`. Every testbench must therefore:

- check results itself (no "look at the waveform" tests)
- print `TEST PASSED` exactly once on success and `TEST FAILED (...)` otherwise
- end with `$finish`, and have a watchdog timeout so a hang fails instead of running forever

Start from [tb_template.v](./tb_template.v). It has `check`/`finish_test` tasks and a watchdog.

## Workflow

1. Copy the template to `sim/tb/tb_<dut>.v` and rename the module to match the file.
2. Instantiate the DUT. Pass small parameters (counter widths, timeouts) so the run takes
   microseconds of simulated time, not seconds. `tb_top` does this with `CNT_BITS(4)`.
3. Write directed stimulus plus checks for normal operation, reset behavior and edge cases
   (wrap-around, full/empty, back-to-back transactions).
4. Run it:
   ```sh
   ./fpga.py sim tb_<dut>                 # whole run ([sim] runtime = "all", ends at $finish)
   ./fpga.py sim tb_<dut> --runtime 50us  # bounded run; still needs TEST PASSED to pass
   ```
5. Run the existing testbenches too (at least `./fpga.py sim`) before finishing.

## Debugging failures

| Where | What |
|---|---|
| `build/logs/sim_<tb>.log` | Vivado-side errors, such as source loading or a testbench not being a valid top. Run `python3 .github/skills/vivado-build/scripts/triage_log.py build/logs/sim_<tb>.log` |
| `build/sim/<tb>/sim.sim/sim_1/behav/xsim/xvlog.log`, `xvhdl.log` | Compile errors (syntax, undeclared identifiers) |
| `.../xsim/elaborate.log` | Elaboration errors (port mismatch, missing module, parameter errors) |
| `.../xsim/simulate.log` | Your `$display` output and runtime errors |

- `error: testbench '<tb>' not found` means no `module <tb>` / `entity <tb>` in the sim or HDL
  sources.
- For waveforms without the GUI, add `initial begin $dumpfile("tb.vcd"); $dumpvars(0, tb_<dut>); end`.
  The VCD lands in the `xsim` directory above. Prefer adding `$display` traces around the
  failing check; they're cheaper to read.
- `./fpga.py sim <tb> --gui` opens the waveform viewer for the user. Don't use it in
  unattended runs, because it blocks.

## Rules

- Fix the DUT, not the testbench, when the testbench's expectation matches the spec. If the
  spec is ambiguous, say so instead of weakening checks.
- Testbenches are not synthesized. Keep them in `sim/`, not `src/hdl/`.
- Sims of designs with MMCM/PLL IP need the lock time (several µs) before checks start; wait
  on `locked` or a reset release rather than a fixed delay when you can.
