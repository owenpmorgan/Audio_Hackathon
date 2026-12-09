# DiffVox host side (Raspberry Pi)

Tools that turn DiffVox effect parameters into the coefficient frame the FPGA loads over the
USB-UART, plus the bit-exact C reference model of the hardware (PEQ, ping-pong delay and mix).
Originally from the DiffVox_FPGA hackathon project.

| File | Contents |
|---|---|
| [diffvox_pack.py](diffvox_pack.py) | parameters (physical units) → PEQ biquad coefficients (RBJ, as DiffVox), delay and mix words → Q4.28 words → frame; sends it and waits for the ACK. `LAYOUT` in this file is the single source of truth for the word map. |
| [example_params.json](example_params.json) | example PEQ, delay and mix settings, also used by the testbenches |
| [diffvox_model.c](diffvox_model.c) | bit-exact fixed-point model of `src/hdl/diffvox` (`biquad_cascade` → `pingpong_delay` → `dry_mix`), plus a float reference whose delay is DiffVox's `rt_delay` and whose mix is `SendFXsAndSum` |

## Sending coefficients

Plug the Arty's micro-USB port into the Pi. The FT2232 shows up as two ports: `/dev/ttyUSB0` is
JTAG and `/dev/ttyUSB1` is the UART (`ls /dev/serial/by-id/` shows it as `...-if01-port0`). Your
user must be in the `dialout` group. Sending needs `pyserial`.

```sh
python3 diffvox_pack.py example_params.json --port /dev/ttyUSB1     # prints ACK (exit 0) or NAK / no reply (exit 1)
```

On the board, LD0 (green) toggles with every accepted frame. With SW0 on (LD1 blue), the
effects are bypassed whatever the coefficients are.

Parameters are physical values. Anything missing takes DiffVox's defaults (a neutral EQ; delay
400 ms, feedback 0.1, gain 0.1, feedback low-pass 8 kHz Q 0.707, both pans centred; dry pan
centred, send 0.01):

```json
{ "fs": 44100,
  "peq": { "pk1": {"freq": 350, "gain": -4.0, "Q": 1.2}, "pk2": {"freq": 3200, "gain": 3.5, "Q": 0.9},
           "ls": {"freq": 110, "gain": 4.0}, "hs": {"freq": 7000, "gain": 5.0},
           "lp": {"freq": 16000, "Q": 0.707}, "hp": {"freq": 18, "Q": 0.707} },
  "delay": { "delay_ms": 120, "feedback": 0.45, "gain": 0.25, "lp": {"freq": 5000, "Q": 0.9},
             "odd_pan": -60, "even_pan": 70 },
  "mix": { "dry_pan": -10, "send": 0.05 } }
```

Delay parameters follow DiffVox's `RealTimeDelay`: `delay_ms` (100-1000 in DiffVox),
`feedback` and `gain` (0-1), the feedback low-pass `lp` (200-16000 Hz, Q 0.5-2), and the pans
of the odd and even echoes on DiffVox's -100 (left) to 100 (right) scale. The hardware's delay
lines hold 22050 samples (500 ms), so `D = round(fs * delay_ms / 1000)` is clamped to
4410-22050 samples with a warning. With feedback near 1 and a resonant low-pass the loop gain
can exceed 1; DiffVox's float model then blows up, the hardware saturates.

The mix follows DiffVox's `SendFXsAndSum` (`pan_direct` and `cross_send` on, as in
`presets/rt_config.yaml`): output = Panning(x) + delay(x) + FDN(x + send · delay(x)), with x the
PEQ output (the compressor's, once it exists). `dry_pan` is the dry signal's pan on the same
-100..100 scale; at the centre both channels get the dry signal at 1.0, as in DiffVox, where
the dry signal is always present. `send` (0-1) feeds the delay into the FDN; it is sent now
but only used once the FDN exists. The output saturates at full scale: a loud input with EQ
boost, dry and echoes can clip, where DiffVox's float output would just exceed 1.0.

From DiffVox's regression model, `params_from_fx(fx)` reads the same values out of a loaded
DiffVox `fx` module (see the comments in `diffvox_pack.py`; untested, needs torch and the DiffVox
repo on the Pi; the delay is `fx[7].effects[0]`, the dry pan `fx[7].pan` and the send
`fx[7].params.sends_0`). Coefficients outside Q4.28 (about +18 dB of
peak/shelf boost) are saturated with a warning.

## Frame format (UART 921600 8N1, little-endian)

| Field | Size | Value |
|---|---|---|
| sync | 2 B | `A5 5A` |
| version | u8 | `FRAME_VERSION` (1) |
| nwords | u16 | `TOTAL_WORDS` (732) |
| payload | nwords × s32 | the word map below |
| checksum | u32 | sum of the payload words mod 2^32 |

- The FPGA replies `0x06` (ACK) or `0x15` (NAK: bad version, length or checksum).
- A frame is 2937 bytes, about 32 ms. Always send whole frames: each one replaces every
  coefficient. Words go into the inactive bank and are swapped in on the next sample only after
  the checksum passes, so a bad or partial frame never reaches the audio.
- A gap of more than 1 ms between bytes mid-frame drops the frame; the next `A5 5A` resyncs.

| Section | Words | Contents | RTL |
|---|---|---|---|
| PEQ | 30 | 6 × [b0 b1 b2 a1 a2], Q4.28, a0 = 1, order PK1 PK2 LS HS LP HP | yes |
| COMP | 16 | compressor/expander | not yet (sent as zeros) |
| DELAY | 16 | ping-pong delay, see below | yes |
| FDN_B / FDN_C | 12 / 12 | FDN reverb 6×2 input, 2×6 output matrices | not yet |
| FDN_U | 36 | FDN 6×6 feedback matrix | not yet |
| FDN_FIR | 582 | 6 attenuation FIRs × 97 taps | not yet |
| FDN_EQ | 20 | reverb post-EQ, 4 biquads | not yet |
| MIX | 8 | dry pan gains and FDN send, see below | yes (send: when the FDN exists) |

DELAY words (one sample of the delay is described in the header of
[diffvox_model.c](diffvox_model.c)):

| Word | Contents |
|---|---|
| 0 | D, delay in samples (integer). The RTL clamps it to 1..`DELAY_MAX_SAMPLES` (22050). |
| 1-5 | feedback low-pass b0·fb, b1·fb, b2·fb, a1, a2 (Q4.28; the feedback gain is folded into b) |
| 6-9 | output gains gLO, gLE, gRO, gRE (Q4.28): gain·√2·cos(odd), gain·√2·cos(even), gain·√2·sin(odd), gain·√2·sin(even), angle = (pan + 100) / 200 · π/2 |
| 10-15 | reserved, 0 |

outL = gLO·yL + gLE·yR and outR = gRO·yL + gRE·yR, where yL and yR are the two lines' outputs
(the odd and even echoes). A new D keeps the line contents; the read pointer wraps to 0 if it
is past the new end.

MIX words:

| Word | Contents |
|---|---|
| 0 | send, delay to FDN (Q4.28), DiffVox's `sends_0` |
| 1-2 | dry gains gDL, gDR (Q4.28): √2·cos, √2·sin of (dry_pan + 100) / 200 · π/2, 1.0 each at the centre |
| 3-7 | reserved, 0 |

L = sat24(floor(gDL·x) + delay outL), R = sat24(floor(gDR·x) + delay outR).

At power-up, before any frame, the RTL runs with the PEQ passthrough, the delay silent (all
gains 0) and the dry gains at 1.0, so both outputs equal the input, with no added latency.
To hear the voice without echoes, send `"delay": {"gain": 0}`; the dry path carries it. Don't
route the voice through the delay as well, or it is doubled.

## Changing the word map or the model

1. Edit `LAYOUT` (and bump `FRAME_VERSION` if a section's size changes).
2. Regenerate the RTL package:
   `python3 diffvox_pack.py --emit-vhdl ../../src/hdl/diffvox/coef_map_pkg.vhd`
3. Regenerate the test vectors from the repository root: `python3 sim/gen_diffvox_vectors.py`
   (needs `gcc`; add `--diffvox PATH` to also check the C model's float delay and mix against a
   DiffVox checkout's `rt_delay` and dry path, which needs numpy).
4. Run `./fpga.py sim tb_pingpong_delay`, `./fpga.py sim tb_dry_mix`,
   `./fpga.py sim tb_diffvox_core` and `./fpga.py sim`.

To try the C model on its own:

```sh
python3 diffvox_pack.py example_params.json --coefs /tmp/coefs.txt --float /tmp/float.txt
gcc -O2 -o /tmp/diffvox_model diffvox_model.c -lm
/tmp/diffvox_model chain /tmp/coefs.txt /tmp/float.txt /tmp/in.txt /tmp/out.txt 17640   # prints the fixed-point vs float error
```
