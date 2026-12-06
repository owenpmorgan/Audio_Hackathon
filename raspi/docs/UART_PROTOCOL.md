# Pi → FPGA UART protocol v1 (DiffVox coefficient banks)

Status: **v1 draft for the FPGA engineer.** The Pi side is implemented and tested against a software
model of the FPGA (`pi/dvx_proto.py`, class `FakeFPGA`). That class is the executable reference
for the behaviour below.

## Physical layer
* UART, **921600 baud** (115200 also supported by the Pi tools via `--baud`), 8 data bits, no parity, 1 stop bit, no flow control
* Pi 5 GPIO14 (pin 8) = Pi TX → FPGA RX; GPIO15 (pin 10) = Pi RX ← FPGA TX; common ground; 3.3 V LVCMOS
* The Pi side passed a loopback test at 115200 and 921600 baud

## Frame format (both directions)

| Bytes | Field | Notes |
|---|---|---|
| 2 | `A5 5A` | start of frame |
| 1 | type | see below |
| 1 | seq | Pi increments per request; the FPGA copies it into the reply |
| 2 | len | payload length, u16 little-endian (0…65535) |
| len | payload | |
| 4 | crc32 | u32 little-endian, CRC-32 over **type, seq, len and payload** (not the `A5 5A`) |

CRC-32 is the standard zlib / Ethernet CRC: reflected polynomial `0xEDB88320`, initial value `0xFFFFFFFF`,
final XOR `0xFFFFFFFF`. Check value: CRC-32 of ASCII `123456789` = `CBF43926`.

The FPGA should resynchronise by scanning for `A5 5A` after any error, and drop frames whose CRC fails
(replying NAK code 1 if the header was readable).

## Commands

| Type | Name | Payload (Pi → FPGA) | Reply type | Reply payload (FPGA → Pi) |
|---|---|---|---|---|
| `0x01` | PING | – | `0x81` | u8 protocol version (=1), u8 flags (0), u32 sample rate (Hz), u16 bank size (bytes) |
| `0x02` | WRITE_BANK | the 2888-byte bank below | `0x82` | u8 status (0 = ok), u32 CRC-32 of the bank bytes as received |
| `0x03` | COMMIT | – | `0x83` | u8 status |
| `0x04` | READ_BANK | u8 which: 0 = active, 1 = shadow | `0x84` | the 2888-byte bank |
| `0x05` | BYPASS | u8 0 = effects on, 1 = bypass (dry signal through) | `0x85` | u8 status |
| `0x06` | ECHO | any bytes | `0x86` | the same bytes |
| | | | `0xFF` NAK | u8 code, u8 offending request type |

NAK codes: 1 = bad CRC, 2 = bad length, 3 = unknown type, 4 = busy / not ready,
5 = bank rejected (its `sample_rate` field doesn't match the FPGA's rate).

**Double buffering:** WRITE_BANK only fills the *shadow* bank; the audio keeps using the *active* bank.
COMMIT copies or swaps shadow → active **at a sample boundary**, so the change can't glitch mid-sample.
The Pi always checks the CRC in the WRITE_BANK reply before sending COMMIT.

**Timing:** one bank is 2898 bytes on the wire, ≈ 31 ms at 921600 baud. The Pi waits up to
2 s (plus transfer time) for each reply.

### Example frames (hex)
```
PING                 Pi → FPGA   A5 5A 01 01 00 00 4E D2 3A 98
PING reply (48 kHz)  FPGA → Pi   A5 5A 81 01 08 00 01 00 80 BB 00 00 48 0B 12 4B 91 48
COMMIT (seq 7)       Pi → FPGA   A5 5A 03 07 00 00 77 66 BE 36
COMMIT reply         FPGA → Pi   A5 5A 83 07 01 00 00 D1 6F 71 AC
NAK bad CRC on WRITE FPGA → Pi   A5 5A FF 09 02 00 01 02 F8 F0 0A 05
```

## Coefficient bank v2 (2888 bytes)

All little-endian; `f32` = IEEE-754 single precision. Biquads are `b0 b1 b2 a1 a2` with a0 = 1:
`y[n] = b0·x[n] + b1·x[n−1] + b2·x[n−2] − a1·y[n−1] − a2·y[n−2]`.
The FPGA may convert to its own fixed-point format on reception, but **READ_BANK must return the
bytes exactly as received**, so the Pi can verify them.

| Offset (bytes) | Field | Type × count | Meaning |
|---|---|---|---|
| 0 | `sample_rate` | u32 × 1 | sample rate the bank was designed for (Hz) |
| 4 | `peq0` | f32 × 5 | main-path biquad 0: peq0 (peak), b0 b1 b2 a1 a2 |
| 24 | `peq1` | f32 × 5 | main-path biquad 1: peq1 (peak), b0 b1 b2 a1 a2 |
| 44 | `peq2` | f32 × 5 | main-path biquad 2: low shelf, b0 b1 b2 a1 a2 |
| 64 | `peq3` | f32 × 5 | main-path biquad 3: high shelf, b0 b1 b2 a1 a2 |
| 84 | `peq4` | f32 × 5 | main-path biquad 4: low-pass, b0 b1 b2 a1 a2 |
| 104 | `peq5` | f32 × 5 | main-path biquad 5: high-pass, b0 b1 b2 a1 a2 |
| 124 | `comp_avg_coef` | f32 × 1 | RMS detector one-pole coef: e += k*(x^2 - e) |
| 128 | `comp_attack` | f32 × 1 | gain smoother coef when target gain < current |
| 132 | `comp_release` | f32 × 1 | gain smoother coef otherwise |
| 136 | `comp_cmp_th` | f32 × 1 | compressor threshold (dB) |
| 140 | `comp_exp_th` | f32 × 1 | expander threshold (dB) |
| 144 | `comp_cmp_slope` | f32 × 1 | 1 - 1/ratio (>= 0) |
| 148 | `comp_exp_slope` | f32 × 1 | 1 - 1/expander ratio (< 0) |
| 152 | `comp_make_up` | f32 × 1 | make-up gain (linear) |
| 156 | `comp_lookahead` | f32 × 1 | lookahead (samples, fractional) |
| 160 | `send` | f32 × 1 | delay -> reverb send gain |
| 164 | `pan` | f32 × 2 | direct path gains L, R |
| 172 | `delay_n` | i32 × 1 | ping-pong delay length (samples) |
| 176 | `delay_fb` | f32 × 5 | feedback low-pass biquad, b-coefs pre-multiplied by feedback |
| 196 | `delay_gain` | f32 × 1 | delay output gain |
| 200 | `delay_odd_pan` | f32 × 2 | odd echoes L, R gains |
| 208 | `delay_even_pan` | f32 × 2 | even echoes L, R gains |
| 216 | `fdn_delay` | i32 × 6 | FDN line lengths (samples, after FIR centring) |
| 240 | `fdn_b` | f32 × 12 | FDN input matrix b[6][2], row-major (line i: L, R) |
| 288 | `fdn_c` | f32 × 12 | FDN output matrix c[2][6], row-major |
| 336 | `fdn_U` | f32 × 36 | FDN feedback matrix U[6][6], row-major (orthogonal) |
| 480 | `fdn_fir` | f32 × 582 | FDN absorption FIRs [6][97], row-major, symmetric |
| 2808 | `rev_eq0` | f32 × 5 | reverb-return biquad 0: rev peak 0 |
| 2828 | `rev_eq1` | f32 × 5 | reverb-return biquad 1: rev peak 1 |
| 2848 | `rev_eq2` | f32 × 5 | reverb-return biquad 2: rev low shelf |
| 2868 | `rev_eq3` | f32 × 5 | reverb-return biquad 3: rev high shelf |
| **2888** | | | **total bank size** |

## Signal flow the bank drives (per sample, mono in → stereo out)

The exact reference is `golden/dvx_golden.py` (`render(x, coefs, "rt")`) and the C version
`firmware/dvx/dvx.c`; both are verified against the authors' model.

1. **EQ:** `h = peq5(peq4(peq3(peq2(peq1(peq0(x))))))`, six biquads in series.
2. **Compressor/expander:**
   `e += comp_avg_coef·(max(h², 1e-8) − e)`; `L = 10·log10(e)`;
   `g_dB = min(0, comp_cmp_slope·(comp_cmp_th − L), comp_exp_slope·(comp_exp_th − L))`; `f = 10^(g_dB/20)`;
   `k = comp_attack if f < g else comp_release`; `g += k·(f − g)` (g starts at 1).
   Look-ahead: delay `h` by `N = ceil(comp_lookahead)` samples and use
   `g_la = g + (N − comp_lookahead)·(g_prev − g)`. Output `s = h_delayed · g_la · comp_make_up`.
3. **Ping-pong delay** (two lines of `delay_n` samples, one biquad state per channel):
   `y0 = line0[rp]`, `y1 = line1[rp]`, `s0 = delay_fb(y0)`, `s1 = delay_fb(y1)`,
   `line0[rp] = s1 + s`, `line1[rp] = s0`, `rp = (rp+1) mod delay_n`.
   Output `dL = delay_gain·(odd_pan[0]·y0 + even_pan[0]·y1)`, `dR` likewise with index 1.
4. **Reverb (FDN):** input per channel `uL = s + send·dL`, `uR = s + send·dR`;
   line inputs `u_i = fdn_b[i][0]·uL + fdn_b[i][1]·uR`. Each line *i* is a delay of `fdn_delay[i]`
   samples whose output `y_i` also feeds a 97-tap FIR: `a_i = Σ_j fdn_fir[i][j]·y_i[n−j]`.
   Feedback written into line *i*: `Σ_j fdn_U[i][j]·a_j + u_i`.
   Output `rL = Σ_i fdn_c[0][i]·y_i`, `rR = Σ_i fdn_c[1][i]·y_i`, then `rev_eq0…3` in series per channel.
5. **Mix:** `outL = pan[0]·s + dL + rL`, `outR = pan[1]·s + dR + rR`.

Resource notes for the XC7A35T: 1 s of delay is up to 48000 samples per line (1.54 Mb for 2 lines at 16 bit).
The 6×97-tap FIRs are ≈ 28 M multiply-accumulates/s at 48 kHz. Presets were fitted on vocals at about −18 LUFS,
so the input gain matters.

## Staged bring-up (FPGA work → Pi command → pass)

| Stage | FPGA implements | Run on the Pi | Pass |
|---|---|---|---|
| 0 | wire UART RX straight to TX in fabric | `python3 pi/fpga_link.py raw-echo` | `0 errors -> PASS` |
| 1 | frame parser + CRC, PING and ECHO | `python3 pi/fpga_link.py -v ping` and `... echo` | PING reply with 48000 / 2888; `echo PASS` |
| 2 | WRITE_BANK into BRAM, CRC in reply | `python3 pi/fpga_link.py verify --preset 37 --no-commit` | `WRITE ok`, CRC matches |
| 3 | READ_BANK (shadow and active), COMMIT | `python3 pi/fpga_link.py verify --preset 37` | `READ ok`, `COMMIT ok`, `RESULT: PASS` |
| 4 | BYPASS + one parameter reaching audio (e.g. `comp_make_up` or `pan` as a gain) | `... bypass on/off`, `verify --preset N` with different presets | audible level/pan change |
| 5 | full chain | `verify --theta results/…/theta_best.npy` + compare with `preview_best.wav` | sounds like the preview; test vectors to follow |

Every stage can be rehearsed without hardware: add `--port emu://`.
