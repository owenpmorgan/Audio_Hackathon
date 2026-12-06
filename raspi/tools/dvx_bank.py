"""
DiffVox coefficient bank, layout v2 (what the Pi sends to the FPGA).

All values little-endian. f32 = IEEE-754 single, i32/u32 = 32-bit integers.
Biquads are stored as (b0, b1, b2, a1, a2), normalised so a0 = 1:
    y[n] = b0 x[n] + b1 x[n-1] + b2 x[n-2] - a1 y[n-1] - a2 y[n-2]

`FIELDS` is the single source of truth: pack(), unpack(), and the table in
docs/UART_PROTOCOL.md are all generated from it.
"""
import struct
import numpy as np

BANK_VERSION = 2
BQ = ["b0", "b1", "b2", "a1", "a2"]
PEQ_NAMES = ["peq0 (peak)", "peq1 (peak)", "low shelf", "high shelf", "low-pass", "high-pass"]
REV_EQ_NAMES = ["rev peak 0", "rev peak 1", "rev low shelf", "rev high shelf"]

# (name, type, count, meaning, getter)  -- getter pulls values out of golden.design() output
FIELDS = [("sample_rate", "u32", 1, "sample rate the bank was designed for (Hz)", lambda c: [c["sr"]])]
for i, nm in enumerate(PEQ_NAMES):
    FIELDS.append((f"peq{i}", "f32", 5, f"main-path biquad {i}: {nm}, b0 b1 b2 a1 a2", lambda c, i=i: c["peq"][i]))
FIELDS += [
    ("comp_avg_coef", "f32", 1, "RMS detector one-pole coef: e += k*(x^2 - e)", lambda c: [c["comp"]["avg_coef"]]),
    ("comp_attack", "f32", 1, "gain smoother coef when target gain < current", lambda c: [c["comp"]["at"]]),
    ("comp_release", "f32", 1, "gain smoother coef otherwise", lambda c: [c["comp"]["rt"]]),
    ("comp_cmp_th", "f32", 1, "compressor threshold (dB)", lambda c: [c["comp"]["cmp_th"]]),
    ("comp_exp_th", "f32", 1, "expander threshold (dB)", lambda c: [c["comp"]["exp_th"]]),
    ("comp_cmp_slope", "f32", 1, "1 - 1/ratio (>= 0)", lambda c: [c["comp"]["cmp_slope"]]),
    ("comp_exp_slope", "f32", 1, "1 - 1/expander ratio (< 0)", lambda c: [c["comp"]["exp_slope"]]),
    ("comp_make_up", "f32", 1, "make-up gain (linear)", lambda c: [c["comp"]["make_up_lin"]]),
    ("comp_lookahead", "f32", 1, "lookahead (samples, fractional)", lambda c: [c["comp"]["lookahead_samples"]]),
    ("send", "f32", 1, "delay -> reverb send gain", lambda c: [c["send"]]),
    ("pan", "f32", 2, "direct path gains L, R", lambda c: c["pan"]),
    ("delay_n", "i32", 1, "ping-pong delay length (samples)", lambda c: [c["delay"]["n"]]),
    ("delay_fb", "f32", 5, "feedback low-pass biquad, b-coefs pre-multiplied by feedback", lambda c: c["delay"]["fb_biquad"]),
    ("delay_gain", "f32", 1, "delay output gain", lambda c: [c["delay"]["gain"]]),
    ("delay_odd_pan", "f32", 2, "odd echoes L, R gains", lambda c: c["delay"]["odd_pan"]),
    ("delay_even_pan", "f32", 2, "even echoes L, R gains", lambda c: c["delay"]["even_pan"]),
    ("fdn_delay", "i32", 6, "FDN line lengths (samples, after FIR centring)", lambda c: c["fdn"]["delays"]),
    ("fdn_b", "f32", 12, "FDN input matrix b[6][2], row-major (line i: L, R)", lambda c: c["fdn"]["b"]),
    ("fdn_c", "f32", 12, "FDN output matrix c[2][6], row-major", lambda c: c["fdn"]["c"]),
    ("fdn_U", "f32", 36, "FDN feedback matrix U[6][6], row-major (orthogonal)", lambda c: c["fdn"]["U"]),
    ("fdn_fir", "f32", 6 * 97, "FDN absorption FIRs [6][97], row-major, symmetric", lambda c: c["fdn"]["firs"]),
]
for i, nm in enumerate(REV_EQ_NAMES):
    FIELDS.append((f"rev_eq{i}", "f32", 5, f"reverb-return biquad {i}: {nm}", lambda c, i=i: c["rev_eq"][i]))

_FMT = {"f32": "f", "i32": "i", "u32": "I"}
STRUCT = struct.Struct("<" + "".join(_FMT[t] * n for _, t, n, _, _ in FIELDS))
BANK_SIZE = STRUCT.size


def pack(coefs: dict) -> bytes:
    vals = []
    for name, t, n, _, get in FIELDS:
        v = np.ravel(np.asarray(get(coefs)))
        assert v.size == n, (name, v.size, n)
        vals += [int(x) for x in v] if t != "f32" else [float(x) for x in v]
    return STRUCT.pack(*vals)


def unpack(blob: bytes) -> dict:
    if len(blob) != BANK_SIZE:
        raise ValueError(f"bank is {len(blob)} bytes, expected {BANK_SIZE}")
    flat = STRUCT.unpack(blob)
    out, k = {}, 0
    for name, t, n, _, _ in FIELDS:
        v = flat[k:k + n]; k += n
        out[name] = v[0] if n == 1 else np.array(v)
    return out


def table_markdown() -> str:
    rows = ["| Offset (bytes) | Field | Type × count | Meaning |", "|---|---|---|---|"]
    off = 0
    for name, t, n, meaning, _ in FIELDS:
        rows.append(f"| {off} | `{name}` | {t} × {n} | {meaning} |")
        off += 4 * n
    rows.append(f"| **{off}** | | | **total bank size** |")
    return "\n".join(rows)
