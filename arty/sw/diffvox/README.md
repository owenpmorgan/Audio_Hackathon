# DiffVox host side (Raspberry Pi)

Tools that turn DiffVox effect parameters into the coefficient frame the FPGA loads over the
USB-UART, plus the bit-exact C reference model of the hardware PEQ. Originally from the
DiffVox_FPGA hackathon project.

| File | Contents |
|---|---|
| [diffvox_pack.py](diffvox_pack.py) | parameters (physical units) → PEQ biquad coefficients (RBJ, as DiffVox) → Q4.28 words → frame; sends it and waits for the ACK. `LAYOUT` in this file is the single source of truth for the word map. |
| [example_params.json](example_params.json) | example PEQ settings, also used by the testbenches |
| [peq_model.c](peq_model.c) | bit-exact fixed-point model of `src/hdl/diffvox/biquad_cascade.vhd`, plus a float reference |

## Sending coefficients

Plug the Arty's micro-USB port into the Pi. The FT2232 shows up as two ports: `/dev/ttyUSB0` is
JTAG and `/dev/ttyUSB1` is the UART (`ls /dev/serial/by-id/` shows it as `...-if01-port0`). Your
user must be in the `dialout` group. Sending needs `pyserial`.

```sh
python3 diffvox_pack.py example_params.json --port /dev/ttyUSB1     # prints ACK (exit 0) or NAK / no reply (exit 1)
```

On the board, LD0 (green) toggles with every accepted frame. With SW0 on (LD1 blue), the
effects are bypassed whatever the coefficients are.

Parameters are physical values. Anything missing takes DiffVox's neutral defaults:

```json
{ "fs": 44100,
  "peq": { "pk1": {"freq": 350, "gain": -4.0, "Q": 1.2}, "pk2": {"freq": 3200, "gain": 3.5, "Q": 0.9},
           "ls": {"freq": 110, "gain": 4.0}, "hs": {"freq": 7000, "gain": 5.0},
           "lp": {"freq": 16000, "Q": 0.707}, "hp": {"freq": 18, "Q": 0.707} } }
```

From DiffVox's regression model, `params_from_fx(fx)` reads the same values out of a loaded
DiffVox `fx` module (see the comments in `diffvox_pack.py`; untested, needs torch and the DiffVox
repo on the Pi). Coefficients outside Q4.28 (about +18 dB of peak/shelf boost) are saturated
with a warning.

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
| DELAY | 16 | ping-pong delay | not yet |
| FDN_B / FDN_C | 12 / 12 | FDN reverb 6×2 input, 2×6 output matrices | not yet |
| FDN_U | 36 | FDN 6×6 feedback matrix | not yet |
| FDN_FIR | 582 | 6 attenuation FIRs × 97 taps | not yet |
| FDN_EQ | 20 | reverb post-EQ, 4 biquads | not yet |
| MIX | 8 | send gain, dry pan, ... | not yet |

## Changing the word map or the model

1. Edit `LAYOUT` (and bump `FRAME_VERSION` if a section's size changes).
2. Regenerate the RTL package:
   `python3 diffvox_pack.py --emit-vhdl ../../src/hdl/diffvox/coef_map_pkg.vhd`
3. Regenerate the test vectors from the repository root: `python3 sim/gen_diffvox_vectors.py`
   (needs `gcc`).
4. Run `./fpga.py sim tb_diffvox_core` and `./fpga.py sim`.

To try the C model on its own:

```sh
python3 diffvox_pack.py example_params.json --coefs /tmp/coefs.txt --float /tmp/float.txt
gcc -O2 -o /tmp/peq_model peq_model.c -lm
/tmp/peq_model /tmp/coefs.txt /tmp/float.txt /tmp/in.txt /tmp/out.txt 8820   # prints the fixed-point vs float error
```
