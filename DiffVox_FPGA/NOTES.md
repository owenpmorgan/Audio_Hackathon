# DiffVox on FPGA - project notes

The DiffVox vocal effects chain (Yu et al., DAFx25, [SonyResearch/diffvox](https://github.com/SonyResearch/diffvox),
MIT) as fixed-point VHDL on a Digilent Arty A7-35T (Artix-7 XC7A35TICSG324-1L). Hackathon project.

## System

```
 Raspberry Pi                                        Arty A7-35T
 ------------                                        -----------
 regression model -> DiffVox params                  uart_rx -> coef_loader -> coef_ram (2 banks)
 diffvox_pack.py  -> coefficients -> frame --UART--> (ACK/NAK back on uart_tx)        |
 I2C: WM8960 / codec setup (no I2C in the FPGA)                                       v
                                       Pmod line in -> I2S rx -> PEQ -> COMP -> DLY/FDN/mix -> I2S tx -> Pmod line out
```

- **The Pi** runs the regression model, which turns the audio into DiffVox parameters. `host/diffvox_pack.py` turns
  those into fixed-point coefficients and sends them as one frame whenever there's a new inference result. The Pi
  also sets up any codec over I2C, so the FPGA has no I2C master.
- **The FPGA** just runs the effects with whatever coefficients it last received. It does no trig and no parameter
  maths, and knows nothing about the model.
- **Audio** goes in and out through a **Digilent Pmod I2S2** on JA (CS5343 ADC line in, CS4344 DAC line out).
  `rtl/i2s2_pmod.vhd` is the I2S master. The FPGA makes MCLK 11.2896 MHz (MMCM), SCLK 2.8224 MHz and LRCK 44.1 kHz
  for both chips. **Set the Pmod's ADC jumper to SLAVE.** DiffVox is mono in, so only the left input is used, and
  the output is stereo.

## Status

| Block | State |
|---|---|
| UART rx/tx (921600 8N1, single clock) | done, simulated |
| Coefficient frame loader, checksum, ACK/NAK, timeout | done, simulated |
| Double-buffered coefficient RAM, swap on a sample boundary | done, simulated |
| PEQ: 6 biquads (PK1 PK2 LS HS LP HP), one shared multiplier | done, **bit-exact against the C model** |
| Python packer: params -> PEQ coefficients -> frame, `--emit-vhdl` word map | done (PEQ section) |
| C fixed-point reference model | done (PEQ) |
| Full build, XC7A35T | 694 LUTs (3%), 1278 FFs (3%), 2 of 90 DSPs, 0.5 of 50 BRAM, +1.25 ns slack at 100 MHz |
| Pmod I2S2 interface + clock crossing (`i2s2_pmod.vhd`) | done, simulated with ADC/DAC models: bit-exact passthrough, 3-sample latency |
| Top level for Arty A7 (`diffvox_top.vhd`, `diffvox_top_arty.xdc`): MMCM, resets, LEDs | done, **bitstream builds** (`synth/diffvox_top_arty.bit`): timing met, 0 critical warnings, no DRC errors |
| Compressor/expander | to do |
| Ping-pong delay | to do |
| FDN reverb + post-EQ | to do |
| Dry pan, sends, stereo mix | to do |

The end-to-end testbench sends the Pi's real frame over the simulated UART pin, first corrupted (expects NAK), then
intact (expects ACK). It then plays 8820 samples (a 20 Hz-20 kHz sweep, a 40 Hz tone and noise) through the chain
and checks every output sample against the C model. Everything passes.

## Running it

```bash
cd sim && ./run_xsim.sh [../host/example_params.json] [n_samples]   # packer -> C model -> xsim, prints PASS/FAIL
cd sim && ./run_top.sh                                               # whole top level with Pmod chip models
vivado -mode batch -source synth/synth_check.tcl                     # from the project root: size and timing
vivado -mode batch -source synth/build.tcl                           # from the project root: synth/diffvox_top_arty.bit
vivado -mode batch -source synth/create_project.tcl                  # from the project root: vivado/diffvox.xpr for the GUI
python3 host/diffvox_pack.py params.json --port /dev/ttyUSB1          # on the Pi: send, wait for ACK
```

`run_xsim.sh` regenerates `rtl/coef_map_pkg.vhd` from the packer every time, so the Pi and the RTL can't disagree on
the word map. Vivado needs to be on the PATH (`/Tools/Xilinx/2025.2/Vivado/bin`).

## Interfaces

### Pi -> FPGA frame (UART 921600 8N1, all fields little-endian)

| Field | Size | Value |
|---|---|---|
| sync | 2 B | `A5 5A` |
| version | u8 | `FRAME_VERSION` (1) |
| nwords | u16 | `TOTAL_WORDS` (732) |
| payload | nwords x s32 | the word map below |
| checksum | u32 | sum of payload words mod 2^32 |

- **Reply:** `0x06` ACK (checked and queued) or `0x15` NAK (bad version, length or checksum).
- **Size:** 2937 bytes, about 32 ms per update at 921600 baud.
- **Always send complete frames.** Words go into the FPGA's inactive bank, which only swaps in once the checksum
  passes, on the next sample. A corrupt or half-received frame never reaches the audio. Each frame replaces the
  whole set.
- **Lost sync:** a gap of more than 1 ms between bytes mid-frame drops the frame, and the next `A5 5A` resyncs it.

### Word map (`LAYOUT` in `host/diffvox_pack.py` is the source of truth)

| Section | Words | Contents | State |
|---|---|---|---|
| PEQ | 30 | 6 x [b0 b1 b2 a1 a2], Q4.28, a0 = 1, order PK1 PK2 LS HS LP HP | **final** |
| COMP | 16 | compressor/expander | provisional |
| DELAY | 16 | ping-pong delay | provisional |
| FDN_B / FDN_C | 12 / 12 | 6x2 input, 2x6 output matrices | provisional |
| FDN_U | 36 | 6x6 orthogonal feedback matrix | provisional |
| FDN_FIR | 582 | 6 attenuation FIRs x 97 taps (`firwin2`, as `rt.py`) | provisional |
| FDN_EQ | 20 | reverb post-EQ, 4 biquads | provisional |
| MIX | 8 | send gain, dry pan, ... | provisional |

The provisional sections are sent as zeros for now and the RTL ignores them. If a section's size changes, bump
`FRAME_VERSION`.

### diffvox_core ports (what the I2S wrapper connects to)

| Port | Direction | Meaning |
|---|---|---|
| `clk` | in | 100 MHz |
| `sample_tick` | in | one-clock pulse per sample, with `audio_in` valid |
| `audio_in` | in | signed 24-bit (mono: DiffVox is mono in) |
| `out_valid`, `audio_out_l/r` | out | stereo result, ready ~50 clocks after the tick |
| `uart_rx_i` / `uart_tx_o` | in / out | to the Pi |
| `frames_ok` | out | count of good frames (LED/debug) |

### Programming the Arty

The FPGA forgets its design at power-off. Two ways to load it:
- **JTAG, for testing:** Hardware Manager -> Program Device -> `synth/diffvox_top_arty.bit`. Gone at power-off.
- **Flash, for the demo:** Hardware Manager -> right-click the device -> Add Configuration Memory Device, pick the
  Arty's flash part (newer boards: `s25fl128sxxxxxx0-spi-x1_x2_x4`; older ones: `mt25ql128-spi-x1_x2_x4` or
  `n25q128-3.3v-spi-x1_x2_x4`, printed on the chip next to the FPGA), give it `synth/diffvox_top_arty.mcs`
  and the `.prm`. Then press PROG or power-cycle. The MODE jumper (JP1) must be fitted for flash boot.
- From the Pi (Vivado doesn't run on ARM): `openFPGALoader -b arty -f synth/diffvox_top_arty.bit` writes the flash,
  `openFPGALoader -b arty synth/diffvox_top_arty.bit` loads over JTAG only.

### Board connections (diffvox_top)

| Signal | Pin | Notes |
|---|---|---|
| Pmod I2S2 | JA (top row DAC: 1 MCLK, 2 LRCK, 3 SCLK, 4 SDIN; bottom row ADC: 7 MCLK, 8 LRCK, 9 SCLK, 10 SDOUT) | ADC jumper on SLAVE |
| UART from the Pi | the Arty's micro-USB port plugged into the Pi (FT2232), 921600 8N1 | `/dev/ttyUSB1` on the Pi (ttyUSB0 is JTAG); also powers the board |
| LD4-LD6 (LED[2:0]) | | count of good frames received (wraps at 8) |
| LD7 (LED[3]) | | audio clock (MMCM) locked |
| RESET (red button) | | resets everything |

Latency, line in to line out: 3 samples (68 us) for the I2S and clock crossing, measured in `tb_diffvox_top`, plus the effects (zero for the PEQ).

## Fixed-point design

- **Samples:** signed 24-bit (Q1.23), saturated between stages.
- **Coefficients:** signed 32-bit Q4.28 (range +-8). The packer warns and saturates if a coefficient doesn't fit:
  a peak or shelf boost above about +18 dB.
- **Biquad:** Direct Form I, 64-bit accumulator, and **first-order error feedback**. The fraction discarded when the
  accumulator is shifted back to 24 bits is added into the next sample's sum. Without it, the 18 Hz high-pass and
  30 Hz low shelf (poles at about 0.997) amplify the rounding noise.
- **One multiplier for the whole PEQ:** about 8 clocks per stage, so 48 clocks per sample out of 2267 available
  (44.1 kHz at 100 MHz). The rest of the chain can share multipliers the same way.
- **Measured accuracy:** against a double-precision float version, the arithmetic error is −108 dB. Rounding the
  coefficients costs more, −84 dB overall, mostly from the 18 Hz HP and 110 Hz LS. Both are far below audibility.
  If it ever matters, a1/a2 could use Q2.30, since they're always below 2 in magnitude.

## Plan, in build order (each step is audible on its own)

1. **On the board:** load `synth/diffvox_top_arty.bit`, send frames from the Pi, listen to the PEQ. LD7 should be on,
   and LD4-LD6 should count up with each ACK.
2. **Compressor/expander** (DiffVox `CompressorExpander`, via `torchcomp`):
   - RMS detector (one pole on x², `avg_coef`).
   - Gain computer in dB with thresholds/ratios `cmp_th/cmp_ratio`, `exp_th/exp_ratio`.
   - Attack/release one-pole smoothing (`at`/`rt` coefficients), then make-up gain.
   - In hardware: log2/exp2 lookup tables with interpolation. Look-ahead becomes a whole-sample delay of the audio,
     dropping DiffVox's fractional sinc.
   - The packer converts DiffVox's per-sample coefficients if fs isn't 44.1 kHz.
3. **Ping-pong delay** (`rt.py: rt_delay`):
   - Two BRAM lines, cross-fed, with the feedback low-pass (the delay's LowPass biquad with feedback folded into b).
   - Gain, then odd/even pans.
   - **BRAM is tight on the 35T (50 x 36 Kb blocks).** DiffVox allows 100-1000 ms. A full second, stereo, at
     18-bit samples is 2 x 44100 / 2048 = 43 blocks; with the FDN's ~7 that is the whole chip. Options: cap the
     delay at ~600-700 ms (~28 blocks, the packer clamps it), or put the delay lines in the Arty's DDR3 (much
     more work). Decide before building it; capping is the hackathon choice.
4. **FDN reverb** (`rt.py: rt_fdn`):
   - 6 lines of 997/1153/1327/1559/1801/2099 samples (fixed in RTL, minus FIR length/2 as rt.py does), about 7 BRAM at 18-bit samples.
   - A 97-tap attenuation FIR per line, the U 6x6 matrix, B and C, then the post-EQ (4 biquads x 2 channels, reusing
     `biquad_cascade`).
   - About 640 multiply-adds per sample. Use one DSP per line.
   - Watch for limit cycles from rounding in the feedback loop.
5. **Mix:** constant-power dry pan (`cos/sin(pan*pi/2)`, computed on the Pi), send level from delay into FDN, sum.

Each step needs a C model extension and a testbench in the same style as the PEQ. Extending the C model against
DiffVox's `rt.py` on the Pi (same params, same input) checks we're implementing the right thing, not just
implementing it consistently.

## Gotchas found so far

- **Fitted at 44.1 kHz.** The FDN delay lengths are in samples, and the compressor's `at/rt/avg_coef` are per-sample
  coefficients. Run the Pmod at 44.1 kHz (MCLK 11.2896 MHz from an MMCM) or have the packer rescale. The PEQ is fine
  at any rate, because the packer takes `fs`.
- **`module2coeffs()` bug in DiffVox** (`modules/fx.py`): it passes Peak's Q and gain in swapped order. DiffVox's
  audio path doesn't use it, and the packer doesn't either, but don't copy it.
- **Mono in, stereo out:** only `audio_in` (one channel) feeds the chain. Pick which Pmod input channel, or average
  L+R, in the I2S wrapper.

## Open questions

- Which Pmod (Digilent Pmod I2S2?) and which header? This sets MCLK/BCLK/LRCK direction and pins.
- Sample rate: 44.1 kHz preferred (see above).
- Confirm the Pi side is DiffVox's regression model (see below), or find out what the team's model outputs.
- The Pi talks to the Arty over its USB cable (`/dev/ttyUSB1`, built-in FTDI driver, no Pi setup). To find it
  for sure: `ls /dev/serial/by-id/` shows `...Digilent...-if01-port0`, the UART half. Your user needs to be in the
  `dialout` group. The alternative (Pi GPIO UART wired to JB) is written up as comments in diffvox_top_arty.xdc.

## What the regression model outputs

DiffVox's regression model (`reg-ckpts/`, `ltng/regression.py`; the WASPAA 2025 follow-up paper, not the DAFx one)
is a CNN. It hears the processed (wet) vocal and outputs a 130-value **parameter vector**, normalised. It does
**not** output filter coefficients. `ito.py` applies it:

```python
pred = model(wet, dry=None) * param_std + param_mu        # param_stats.pt
fx.load_state_dict(vec2dict(pred), strict=False)          # fx from presets/fx_config.yaml
```

The vector is DiffVox's raw parameters. `fx`'s parametrisations (sigmoid, min/max, exp, matrix_exp) give physical
values when read. So on the Pi: do those two lines, then `params_from_fx(fx)` (in `diffvox_pack.py`, untested
without torch here), then `build_words`, `build_frame` and `send`. That uses DiffVox's own maths for every
conversion, so nothing is re-implemented on the Pi.

## Files

```
host/diffvox_pack.py       params -> coefficients -> frame; send; --emit-vhdl
host/example_params.json   example PEQ settings (physical units)
model/peq_model.c          bit-exact C model of the PEQ + float reference
rtl/coef_map_pkg.vhd       GENERATED word map
rtl/uart_rx.vhd, uart_tx.vhd, coef_loader.vhd, coef_ram.vhd, biquad_cascade.vhd, diffvox_core.vhd
rtl/i2s2_pmod.vhd          Pmod I2S2 master + clock crossing
rtl/biquad_fixed.vhd       one biquad set by generics (HP/LP/PK/LS/HS/THRU), standalone, for trying in other designs
rtl/diffvox_top.vhd        Arty A7 top level
rtl/diffvox_top_arty.xdc   Arty A7-35T pins (from Digilent's Arty-A7-35-Master.xdc)
tb/tb_diffvox_core.vhd     UART frame + audio, compared with the C model
tb/tb_diffvox_top.vhd      whole top level with Pmod ADC/DAC models
tb/tb_biquad_fixed.vhd     THRU exact, HP 200 Hz blocks DC and passes 1 kHz (sim/run_biquad_fixed.sh)
sim/run_xsim.sh            regenerate test data and simulate the core
sim/run_top.sh             simulate the top level
synth/synth_check.tcl      size/timing check for xc7a35ticsg324-1L (core only)
synth/build.tcl            full build -> synth/diffvox_top_arty.bit (JTAG) and .mcs/.prm (flash)
synth/create_project.tcl   makes vivado/diffvox.xpr (GUI project referencing these files; disposable)
```
