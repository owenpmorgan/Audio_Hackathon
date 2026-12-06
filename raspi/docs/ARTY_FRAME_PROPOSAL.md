# Filling the Arty frame: proposal for the provisional sections

For the FPGA team. This is about `host/diffvox_pack.py` (FRAME_VERSION 1, 732 words). The Pi side now
builds this frame directly: `pi/arty_link.py`, also used by `pi/match.py --protocol arty` (the default).

## What already agrees

* **Frame format:** unchanged. `A5 5A`, version, nwords, 732 × s32, word-sum checksum, ACK `0x06` / NAK `0x15`.
* **PEQ:** our design (44.1 kHz; also checked at 48 kHz) produces **the same 30 Q4.28 words as `diffvox_pack.py`** for all 365 DiffVox
  presets. This was checked with your script (`pi/arty_link.py --cross-check path/to/diffvox_pack.py`) and by
  running your tool on the JSON we export (`--their-json`).
* **Q4.28 fits** every filter, matrix and FIR value across all 365 presets. The largest is 6.24 in a PEQ
  biquad, against the ±8 limit. Rounding error is about 2e-9.

## What doesn't fit Q4.28 (worst case across the presets)

| Value | Worst case | Proposed format |
|---|---|---|
| compressor / expander thresholds | −62.2 dB | Q16.16 (dB) |
| expander slope `1 − 1/ratio` | −9.13 | Q16.16 |
| look-ahead | 87.7 samples | integer N + Q4.28 fraction |
| delay length | 47,670 samples | integer |

## Proposed contents of the provisional sections

Word index is relative to the section base. Unlisted words are 0 (reserved).

**COMP (16)**

| Word | Value | Format |
|---|---|---|
| 0 | RMS detector coef `k`: `e += k·(x² − e)` | Q4.28 |
| 1 | attack coef (used when target gain < current gain) | Q4.28 |
| 2 | release coef | Q4.28 |
| 3 | compressor threshold (dB) | Q16.16 |
| 4 | expander threshold (dB) | Q16.16 |
| 5 | compressor slope `1 − 1/ratio` | Q4.28 |
| 6 | expander slope `1 − 1/ratio` (negative) | Q16.16 |
| 7 | make-up gain (linear) | Q4.28 |
| 8 | look-ahead N (integer samples: delay the audio by N) | int32 |
| 9 | look-ahead fraction `N − L` (weight of the previous gain sample) | Q4.28 |

**DELAY (16)**

| Word | Value | Format |
|---|---|---|
| 0 | delay length (samples) | int32 |
| 1–5 | feedback low-pass b0 b1 b2 a1 a2, b-coefficients pre-multiplied by the feedback gain | Q4.28 |
| 6 | delay output gain | Q4.28 |
| 7, 8 | odd echoes → L, R | Q4.28 |
| 9, 10 | even echoes → L, R | Q4.28 |

**FDN_B, FDN_C, FDN_U, FDN_FIR, FDN_EQ:** as named in your LAYOUT, row-major, Q4.28.
FIR taps are `[line][tap]`, symmetric, 97 taps.

**MIX (8)**

| Word | Value | Format |
|---|---|---|
| 0 | delay → reverb send | Q4.28 |
| 1, 2 | direct path L, R gains | Q4.28 |
| 3 | sample rate the frame was designed for (44100) | int32 |

**FDN line lengths aren't in the frame.** At 44.1 kHz (DiffVox's native rate) they are fixed, so they can be
RTL constants: **949, 1105, 1279, 1511, 1753, 2051** samples (DiffVox's 997…2099 minus the 48-sample FIR centre).

The per-sample processing these values drive is written out in `docs/UART_PROTOCOL.md`
("Signal flow the bank drives"). The executable reference is `golden/dvx_golden.py`.

## Three suggestions

1. **Sample rate:** the system runs at 44.1 kHz, matching DiffVox and `peq_float()`'s default. MIX word 3
   carries 44100 so the RTL can reject a frame designed for another rate.
2. **Verification (agreed):** after a good frame, reply `0x06` (ACK) **followed by the 4-byte checksum the FPGA
   computed** (u32 little-endian). The Pi already reads it if present and reports
   `ACK, FPGA checksum … matches`. Without it, the Pi reports `FPGA doesn't echo its checksum yet`.
   A full readback command would be better still (`docs/UART_PROTOCOL.md` has one).
3. **Checksum strength.** A word sum can't detect two words being swapped or offsetting errors. It's fine for
   a demo; CRC-32 is cheap in fabric if you want more.

## Tools on the Pi

```
python3 pi/arty_link.py --preset 37 --port /dev/ttyUSB1                # build, show decoded settings, send, wait for ACK
python3 pi/arty_link.py --preset 37 --hex frame.hex --coefs coefs.txt  # testbench inputs
python3 pi/arty_link.py --preset 37 --their-json params.json           # JSON for diffvox_pack.py
python3 pi/arty_link.py --preset 37 --port emu://                      # software FPGA (checks version/length/checksum)
python3 pi/arty_link.py --toggle 318 --port /dev/ttyUSB1               # A/B flat <-> preset every 4 s, with EQ readout
```

## Headroom in the PEQ cascade (found against the `arty/` RTL)

`biquad_cascade.vhd` saturates **every stage** to 24 bits. A boost early in the chain can therefore clip
even when a later stage cuts it back. Tested bit-exactly with the C model (`peq_model.c`'s `bq_fix_run`)
on a vocal-like signal at −18 LUFS (peaks −5 dBFS):

| Setting | Clipped samples as designed | After Pi-side gain staging + output trim |
|---|---|---|
| radio | 0 | 0 (101 dB match to float) |
| preset 318 / 4 / 343 | 1824 / 11847 / 10230 | 0 / 0 / 0 (100–113 dB match) |

**Pi-side fix, now the default in `pi/arty_link.py` and `pi/match.py`:** the b-coefficients are
rescaled between stages so no intermediate stage's peak gain exceeds 0 dB, without changing the overall
curve. The overall gain is also capped at 0 dB at its peak frequency ("output trim"), so an input that
doesn't clip can't make the output clip. Boosted settings play quieter instead of distorting. The trim
is printed (e.g. radio −8.2 dB, preset 4 −18.5 dB); `--no-trim` / `--no-gain-stage` turn it off.
All 365 presets fit Q4.28 after staging.

**Optional RTL improvement:** carry a few guard bits between stages (e.g. 28-bit internal samples) and
saturate only at the output. Then the Pi wouldn't need to rebalance, and boosts could use the full output
range.
