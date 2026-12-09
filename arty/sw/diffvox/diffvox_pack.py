#!/usr/bin/env python3
"""
diffvox_pack.py - turn DiffVox effect parameters into the coefficient frame the FPGA loads.

Runs on the Raspberry Pi after each inference. Pure Python for the parts done so far (PEQ and
ping-pong delay, dry mix); the FDN reverb filters will need scipy (firwin2), as in DiffVox's modules/rt.py.

    python3 diffvox_pack.py params.json --port /dev/ttyUSB1          # compute, send, wait for ACK
    python3 diffvox_pack.py params.json --hex frame.hex \\
            --coefs coefs.txt --float float.txt                       # files for the C model / testbench
    python3 diffvox_pack.py --emit-vhdl ../../src/hdl/diffvox/coef_map_pkg.vhd   # regenerate the RTL word map

THE FRAME (UART, 8N1, 921600 baud by default; all multi-byte fields little-endian)
    0xA5 0x5A            sync
    version   u8         FRAME_VERSION
    nwords    u16        number of 32-bit payload words (must equal TOTAL_WORDS)
    payload   nwords x s32
    checksum  u32        sum of the payload words, mod 2^32
The FPGA answers 0x06 (ACK) once the frame is checked and queued, or 0x15 (NAK) if the
version, length or checksum is wrong. A good frame is written into the FPGA's inactive
coefficient bank and swapped in on the next sample, so a frame must always be COMPLETE.

THE WORD MAP is LAYOUT below: the single source of truth. --emit-vhdl writes it into
src/hdl/diffvox/coef_map_pkg.vhd so the RTL can't drift from it.
"""

import argparse
import json
import math
import struct
import sys
import time

FRAME_VERSION = 1
SYNC = b"\xA5\x5A"
ACK, NAK = 0x06, 0x15

COEF_FRAC = 28                      # coefficients are signed 32-bit Q4.28 (range +-8)
COEF_MAX = (1 << 31) - 1
COEF_MIN = -(1 << 31)

# Ping-pong delay lines: 24-bit samples in BRAM, 22050 samples (500 ms) each. DiffVox allows
# 100..1000 ms; longer delays are clamped (84% of DiffVox's fitted presets fit unclamped).
DELAY_MAX_SAMPLES = 22050
DELAY_MIN_SAMPLES = 4410

# (name, words, format/meaning). Order = order in the payload.
LAYOUT = [
    ("PEQ",      30,     "6 biquads x [b0 b1 b2 a1 a2], Q4.28, a0 = 1. Order PK1 PK2 LS HS LP HP"),
    ("COMP",     16,     "compressor/expander - provisional"),
    ("DELAY",    16,     "ping-pong delay: D (samples), b0 b1 b2 (x feedback) a1 a2, gLO gLE gRO gRE, 6 x 0"),
    ("FDN_B",    12,     "6x2 input matrix - provisional"),
    ("FDN_C",    12,     "2x6 output matrix - provisional"),
    ("FDN_U",    36,     "6x6 orthogonal feedback matrix - provisional"),
    ("FDN_FIR",  6 * 97, "6 attenuation FIRs x 97 taps (firwin2, as rt.py) - provisional"),
    ("FDN_EQ",   20,     "reverb post-EQ: 4 biquads x [b0 b1 b2 a1 a2] - provisional"),
    ("MIX",      8,      "mix: send (delay to FDN), dry gL, dry gR (Q4.28), 5 x 0"),
]


def offsets():
    o, out = 0, {}
    for name, n, _ in LAYOUT:
        out[name] = (o, n)
        o += n
    return out, o


OFFSETS, TOTAL_WORDS = offsets()

# ============================================================================================
#  Biquads: the formulas DiffVox uses (modules/functional.py, RBJ Audio EQ Cookbook).
#  Each returns (b0, b1, b2, a1, a2) normalised so a0 = 1.
#  NB: DiffVox's module2coeffs() passes Peak's Q and gain in swapped order; its audio path
#  doesn't use it, and neither do we. These take keyword-correct arguments.
# ============================================================================================


def _norm(b0, b1, b2, a0, a1, a2):
    return (b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0)


def peak(fs, freq, gain, Q):
    w0 = 2 * math.pi * freq / fs
    A = 10 ** (gain / 40)
    alpha = math.sin(w0) / (2 * Q)
    c = math.cos(w0)
    return _norm(1 + alpha * A, -2 * c, 1 - alpha * A, 1 + alpha / A, -2 * c, 1 - alpha / A)


def lowshelf(fs, freq, gain, Q=0.707):
    w0 = 2 * math.pi * freq / fs
    A = 10 ** (gain / 40)
    alpha = math.sin(w0) / (2 * Q)
    c, sA = math.cos(w0), math.sqrt(A)
    return _norm(A * (A + 1 - (A - 1) * c + 2 * alpha * sA),
                 2 * A * (A - 1 - (A + 1) * c),
                 A * (A + 1 - (A - 1) * c - 2 * alpha * sA),
                 A + 1 + (A - 1) * c + 2 * alpha * sA,
                 -2 * (A - 1 + (A + 1) * c),
                 A + 1 + (A - 1) * c - 2 * alpha * sA)


def highshelf(fs, freq, gain, Q=0.707):
    w0 = 2 * math.pi * freq / fs
    A = 10 ** (gain / 40)
    alpha = math.sin(w0) / (2 * Q)
    c, sA = math.cos(w0), math.sqrt(A)
    return _norm(A * (A + 1 + (A - 1) * c + 2 * alpha * sA),
                 -2 * A * (A - 1 + (A + 1) * c),
                 A * (A + 1 + (A - 1) * c - 2 * alpha * sA),
                 A + 1 - (A - 1) * c + 2 * alpha * sA,
                 2 * (A - 1 - (A + 1) * c),
                 A + 1 - (A - 1) * c - 2 * alpha * sA)


def lowpass(fs, freq, Q):
    w0 = 2 * math.pi * freq / fs
    alpha = math.sin(w0) / (2 * Q)
    c = math.cos(w0)
    return _norm((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + alpha, -2 * c, 1 - alpha)


def highpass(fs, freq, Q):
    w0 = 2 * math.pi * freq / fs
    alpha = math.sin(w0) / (2 * Q)
    c = math.cos(w0)
    return _norm((1 + c) / 2, -1 - c, (1 + c) / 2, 1 + alpha, -2 * c, 1 - alpha)


# ============================================================================================
#  Parameters -> float coefficients -> fixed-point words
# ============================================================================================

# DiffVox's defaults (presets/rt_config.yaml): a neutral EQ, used for anything missing.
DEFAULT_PEQ = {
    "pk1": {"freq": 800.0,   "gain": 0.0, "Q": 0.707},
    "pk2": {"freq": 4000.0,  "gain": 0.0, "Q": 0.707},
    "ls":  {"freq": 115.0,   "gain": 0.0},
    "hs":  {"freq": 6000.0,  "gain": 0.0},
    "lp":  {"freq": 17500.0, "Q": 0.707},
    "hp":  {"freq": 200.0,   "Q": 0.707},
}


def peq_float(params):
    """The 6 PEQ biquads as floats, in hardware order PK1 PK2 LS HS LP HP."""
    fs = params.get("fs", 44100)
    p = {k: dict(DEFAULT_PEQ[k], **params.get("peq", {}).get(k, {})) for k in DEFAULT_PEQ}
    return [
        peak(fs, p["pk1"]["freq"], p["pk1"]["gain"], p["pk1"]["Q"]),
        peak(fs, p["pk2"]["freq"], p["pk2"]["gain"], p["pk2"]["Q"]),
        lowshelf(fs, p["ls"]["freq"], p["ls"]["gain"]),
        highshelf(fs, p["hs"]["freq"], p["hs"]["gain"]),
        lowpass(fs, p["lp"]["freq"], p["lp"]["Q"]),
        highpass(fs, p["hp"]["freq"], p["hp"]["Q"]),
    ]


# DiffVox's RealTimeDelay defaults (presets/rt_config.yaml, modules/fx.py). Pans are DiffVox's
# -100 (left) .. 100 (right) scale, 0 = centre.
DEFAULT_DELAY = {
    "delay_ms": 400.0, "feedback": 0.1, "gain": 0.1,
    "lp": {"freq": 8000.0, "Q": 0.707},
    "odd_pan": 0.0, "even_pan": 0.0,
}


def delay_float(params):
    """The delay as DiffVox's RealTimeDelay computes it (modules/rt.py), with D clamped to the
    hardware's line length. Returns D (samples), the feedback low-pass (b0 b1 b2 a1 a2) with
    the feedback folded into b, and the output gains gLO gLE gRO gRE:
      outL = gLO * yL + gLE * yR,  outR = gRO * yL + gRE * yR   (yL/yR = odd/even taps)"""
    fs = params.get("fs", 44100)
    d = dict(DEFAULT_DELAY, **params.get("delay", {}))
    d["lp"] = dict(DEFAULT_DELAY["lp"], **d.get("lp", {}))
    D = round(fs * d["delay_ms"] * 0.001)
    if not DELAY_MIN_SAMPLES <= D <= DELAY_MAX_SAMPLES:
        Dc = max(DELAY_MIN_SAMPLES, min(DELAY_MAX_SAMPLES, D))
        print(f"warning: delay {d['delay_ms']:.1f} ms = {D} samples, clamped to {Dc} "
              f"({Dc * 1000 / fs:.1f} ms)", file=sys.stderr)
        D = Dc
    fb = d["feedback"]
    b0, b1, b2, a1, a2 = lowpass(fs, d["lp"]["freq"], d["lp"]["Q"])
    g = []
    for pan in (d["odd_pan"], d["even_pan"]):
        angle = (pan + 100) / 200 * math.pi * 0.5               # Panning: pan01 * pi/2
        g.append((math.cos(angle) * math.sqrt(2), math.sin(angle) * math.sqrt(2)))
    gain = d["gain"]
    gains = (gain * g[0][0], gain * g[1][0], gain * g[0][1], gain * g[1][1])
    return D, (b0 * fb, b1 * fb, b2 * fb, a1, a2), gains


def delay_words(params):
    """The DELAY section of the payload (DELAY_WORDS words)."""
    D, bq, gains = delay_float(params)
    names = "b0 b1 b2 a1 a2".split() + "gLO gLE gRO gRE".split()
    w = [D] + [to_q(c, what=f"DELAY.{n}") for c, n in zip(bq + gains, names)]
    return w + [0] * (OFFSETS["DELAY"][1] - len(w))


# DiffVox's SendFXsAndSum(delay, FDN, cross_send=True, pan_direct=True): the output is
#   Panning(x) + delay(x) + FDN(x + send * delay(x))
# x = the chain's signal before the sends (here the PEQ output). dry_pan is DiffVox's -100..100
# scale (0 = centre = gain 1.0 on both channels), send its sends_0 (0..1, default 0.01).
DEFAULT_MIX = {"dry_pan": 0.0, "send": 0.01}


def mix_float(params):
    """(send, dry gL, dry gR) as DiffVox computes them."""
    m = dict(DEFAULT_MIX, **params.get("mix", {}))
    angle = (m["dry_pan"] + 100) / 200 * math.pi * 0.5
    return m["send"], math.cos(angle) * math.sqrt(2), math.sin(angle) * math.sqrt(2)


def mix_words(params):
    """The MIX section of the payload (MIX_WORDS words)."""
    w = [to_q(c, what=f"MIX.{n}") for c, n in zip(mix_float(params), ("send", "dry_gL", "dry_gR"))]
    return w + [0] * (OFFSETS["MIX"][1] - len(w))


def float_coefs(params):
    """Unquantised coefficients for the C model's float reference, in its file order:
    30 PEQ values, then D, the 5 delay filter values, the 4 delay gains and the 2 dry gains."""
    D, bq, gains = delay_float(params)
    _, gl, gr = mix_float(params)
    return [c for b in peq_float(params) for c in b] + [D] + list(bq) + list(gains) + [gl, gr]


# ============================================================================================
#  From DiffVox's regression model
#
#  The regression CNN (DiffVox repo: reg-ckpts/, ltng/regression.py) does NOT output filter
#  coefficients. It outputs a 130-value parameter vector, normalised; ito.py turns it into
#  effect settings like this:
#
#      pred = model(wet, dry=None) * param_std + param_mu      # param_stats.pt
#      fx.load_state_dict(vec2dict(pred), strict=False)        # fx built from presets/fx_config.yaml
#
#  The vector holds DiffVox's raw (unconstrained) parameters; fx's parametrisations (sigmoid,
#  min/max ranges, exp for Q, matrix_exp for the FDN's U) turn them into physical values when
#  read. So the simplest exact route on the Pi is: do the two lines above, then
#
#      params = params_from_fx(fx)
#      send(build_frame(build_words(params)), "/dev/ttyUSB1", 921600)
#
#  UNTESTED here (needs torch + the DiffVox repo, which are on the Pi). The module order is
#  that of presets/fx_config.yaml: 0 Peak, 1 Peak, 2 LowShelf, 3 HighShelf, 4 LowPass,
#  5 HighPass, 6 CompressorExpander, 7 SendFXsAndSum(delay, FDN), so the delay is
#  fx[7].effects[0] (RealTimeDelay, with its LowPass in .eq and Panning in .odd_pan/.even_pan);
#  fx[7].pan is the dry signal's Panning and fx[7].params.sends_0 the delay-to-FDN send.
# ============================================================================================


def params_from_fx(fx, fs=44100):
    """Physical parameters from a DiffVox fx model (torch.nn.Sequential), as build_words expects."""
    v = lambda t: float(t.item())
    pk1, pk2, ls, hs, lp, hp = (fx[i] for i in range(6))
    dly = fx[7].effects[0]
    pan = lambda p: v(p.params.pan) * 200 - 100              # Panning stores (pan + 100) / 200
    return {
        "fs": fs,
        "peq": {
            "pk1": {"freq": v(pk1.params.freq), "gain": v(pk1.params.gain), "Q": v(pk1.params.Q)},
            "pk2": {"freq": v(pk2.params.freq), "gain": v(pk2.params.gain), "Q": v(pk2.params.Q)},
            "ls":  {"freq": v(ls.params.freq),  "gain": v(ls.params.gain)},
            "hs":  {"freq": v(hs.params.freq),  "gain": v(hs.params.gain)},
            "lp":  {"freq": v(lp.params.freq),  "Q": v(lp.params.Q)},
            "hp":  {"freq": v(hp.params.freq),  "Q": v(hp.params.Q)},
        },
        "delay": {
            "delay_ms": v(dly.params.delay), "feedback": v(dly.params.feedback),
            "gain": v(dly.params.gain),
            "lp": {"freq": v(dly.eq.params.freq), "Q": v(dly.eq.params.Q)},
            "odd_pan": pan(dly.odd_pan), "even_pan": pan(dly.even_pan),
        },
        "mix": {"dry_pan": pan(fx[7].pan), "send": v(fx[7].params.sends_0[0])},
        # TODO: "comp" from fx[6], "fdn" from fx[7].effects[1], when the RTL has them.
    }


def to_q(x, frac=COEF_FRAC, what=""):
    v = int(round(x * (1 << frac)))
    if v > COEF_MAX or v < COEF_MIN:
        print(f"warning: {what} = {x:.4f} out of Q{31 - frac + 1}.{frac} range, saturated",
              file=sys.stderr)
        v = max(COEF_MIN, min(COEF_MAX, v))
    return v


def build_words(params):
    words = [0] * TOTAL_WORDS
    o, _ = OFFSETS["PEQ"]
    names = ["PK1", "PK2", "LS", "HS", "LP", "HP"]
    for i, bq in enumerate(peq_float(params)):
        for j, c in enumerate(bq):
            words[o + 5 * i + j] = to_q(c, what=f"{names[i]}.{'b0 b1 b2 a1 a2'.split()[j]}")
    o, n = OFFSETS["DELAY"]
    words[o:o + n] = delay_words(params)
    o, n = OFFSETS["MIX"]
    words[o:o + n] = mix_words(params)
    # TODO: COMP, FDN_*. Until then they're sent as zeros and ignored by the RTL.
    return words


def build_frame(words):
    assert len(words) == TOTAL_WORDS
    payload = struct.pack(f"<{len(words)}i", *words)
    checksum = sum(w & 0xFFFFFFFF for w in words) & 0xFFFFFFFF
    return SYNC + struct.pack("<BH", FRAME_VERSION, len(words)) + payload + struct.pack("<I", checksum)


# ============================================================================================
#  Outputs
# ============================================================================================


def send(frame, port, baud, timeout=1.0):
    import serial   # pyserial; only needed when actually sending
    with serial.Serial(port, baud, timeout=timeout) as s:
        s.reset_input_buffer()
        t0 = time.time()
        s.write(frame)
        s.flush()
        r = s.read(1)
        dt = (time.time() - t0) * 1000
    if r == bytes([ACK]):
        print(f"ACK ({len(frame)} bytes, {dt:.0f} ms)")
        return True
    print("NAK" if r == bytes([NAK]) else f"no reply ({r!r})", file=sys.stderr)
    return False


def emit_vhdl(path):
    lines = [
        "-- coef_map_pkg.vhd - GENERATED by sw/diffvox/diffvox_pack.py --emit-vhdl. Do not edit:",
        "-- change LAYOUT in diffvox_pack.py and regenerate, so the Pi and the FPGA agree.",
        "package coef_map_pkg is",
        f"    constant FRAME_VERSION : natural := {FRAME_VERSION};",
        f"    constant TOTAL_WORDS   : natural := {TOTAL_WORDS};",
        f"    constant COEF_FRAC     : natural := {COEF_FRAC};",
        f"    constant DELAY_MAX_SAMPLES : natural := {DELAY_MAX_SAMPLES};",
    ]
    for name, n, desc in LAYOUT:
        o, _ = OFFSETS[name]
        lines.append(f"    -- {desc}")
        lines.append(f"    constant {name}_BASE : natural := {o};")
        lines.append(f"    constant {name}_WORDS : natural := {n};")
    lines.append("end package;")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"wrote {path}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("params", nargs="?", help="JSON file of DiffVox parameters (physical units)")
    ap.add_argument("--port", help="serial port to send to, e.g. /dev/ttyUSB1 (Arty plugged into the Pi by USB)")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--bin", help="write the raw frame here")
    ap.add_argument("--hex", help="write the frame as one hex byte per line (testbench input)")
    ap.add_argument("--coefs", help="write the payload words, one decimal per line (C model input)")
    ap.add_argument("--float", dest="float_out", help="write the unquantised coefficients (C model float reference)")
    ap.add_argument("--emit-vhdl", help="write the word map as a VHDL package")
    a = ap.parse_args()

    if a.emit_vhdl:
        emit_vhdl(a.emit_vhdl)
    if not a.params:
        return

    with open(a.params) as f:
        params = json.load(f)
    words = build_words(params)
    frame = build_frame(words)
    print(f"frame: {len(frame)} bytes, {TOTAL_WORDS} words, "
          f"{len(frame) * 10 / a.baud * 1000:.1f} ms at {a.baud} baud")

    if a.bin:
        open(a.bin, "wb").write(frame)
    if a.hex:
        open(a.hex, "w").write("".join(f"{b:02X}\n" for b in frame))
    if a.coefs:
        open(a.coefs, "w").write("".join(f"{w}\n" for w in words))
    if a.float_out:
        open(a.float_out, "w").write("".join(f"{c:.17g}\n" for c in float_coefs(params)))
    if a.port:
        sys.exit(0 if send(frame, a.port, a.baud) else 1)


if __name__ == "__main__":
    main()
