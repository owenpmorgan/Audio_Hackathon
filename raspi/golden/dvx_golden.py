"""
DiffVox real-time chain -- numpy golden reference (no torch).

Three layers, mirroring what the embedded system will do:

    decode(theta)      130 raw logits  -> physical parameters (Hz, dB, ms, ...)
    design(params)     physical params -> DSP coefficients (biquads, FIRs, matrices)
    render(x, coefs)   mono float input -> stereo output, sample by sample

Matches modules/rt.py + presets/rt_config.yaml from SonyResearch/diffvox.
Layout of the 130-dim vector follows presets/*/info.json (U stored as its
15 strictly-upper-triangular entries, row-major).
"""
from __future__ import annotations
import math
import numpy as np
from scipy.signal import firwin2, lfilter
from scipy.linalg import expm

SR = 44100
FDN_DELAYS = np.array([997, 1153, 1327, 1559, 1801, 2099])
FDN_NDECAY = 49              # gamma frequency points -> FIR of 2*49-1 = 97 taps
FDN_T60 = 12 * 0.75          # ir_duration * 0.75  (rt_config: ir_duration = 12)
COMP_MAX_LOOKAHEAD_MS = 15.0
DELAY_MIN_MS, DELAY_MAX_MS = 100.0, 1000.0

# (name, size) in vector order
LAYOUT = [
    ("peq0_gain", 1), ("peq0_freq", 1), ("peq0_q", 1),
    ("peq1_gain", 1), ("peq1_freq", 1), ("peq1_q", 1),
    ("ls_gain", 1), ("ls_freq", 1),
    ("hs_gain", 1), ("hs_freq", 1),
    ("lp_freq", 1), ("lp_q", 1),
    ("hp_freq", 1), ("hp_q", 1),
    ("cmp_th", 1), ("exp_th", 1), ("make_up", 1), ("lookahead", 1),
    ("at", 1), ("rt", 1), ("avg_coef", 1), ("cmp_ratio", 1), ("exp_ratio", 1),
    ("send", 1),
    ("dly_ms", 1), ("dly_fb", 1), ("dly_gain", 1), ("dly_lp_freq", 1), ("dly_lp_q", 1),
    ("dly_odd_pan", 1), ("dly_even_pan", 1),
    ("fdn_b", 12), ("fdn_c", 12), ("fdn_gamma", 49), ("fdn_U", 15),
    ("rev_peq0_gain", 1), ("rev_peq0_freq", 1), ("rev_peq0_q", 1),
    ("rev_peq1_gain", 1), ("rev_peq1_freq", 1), ("rev_peq1_q", 1),
    ("rev_ls_gain", 1), ("rev_ls_freq", 1),
    ("rev_hs_gain", 1), ("rev_hs_freq", 1),
    ("pan", 1),
]
assert sum(n for _, n in LAYOUT) == 130

OFFSETS = {}
_o = 0
for _k, _n in LAYOUT:
    OFFSETS[_k] = (_o, _n)
    _o += _n


# ---------------------------------------------------------------- decode ---
def sig(x):
    return 1.0 / (1.0 + np.exp(-x))


def minmax(x, lo, hi):
    return sig(x) * (hi - lo) + lo


def db2amp(x):
    return 10.0 ** (np.asarray(x) / 20.0)


def split(theta):
    theta = np.asarray(theta, dtype=np.float64)
    assert theta.shape == (130,)
    return {k: theta[o:o + n] if n > 1 else theta[o] for k, (o, n) in OFFSETS.items()}


def decode(theta) -> dict:
    """130 raw logits -> physical parameters (same parametrisations as fx.py)."""
    r = split(theta)
    p = {}
    p["peq0"] = dict(gain=r["peq0_gain"], freq=minmax(r["peq0_freq"], 33, 5400), q=minmax(r["peq0_q"], 0.2, 20))
    p["peq1"] = dict(gain=r["peq1_gain"], freq=minmax(r["peq1_freq"], 200, 17500), q=minmax(r["peq1_q"], 0.2, 20))
    p["ls"] = dict(gain=r["ls_gain"], freq=minmax(r["ls_freq"], 30, 200), q=0.707)
    p["hs"] = dict(gain=r["hs_gain"], freq=minmax(r["hs_freq"], 750, 8300), q=0.707)
    p["lp"] = dict(freq=minmax(r["lp_freq"], 200, 18000), q=minmax(r["lp_q"], 0.5, 10))
    p["hp"] = dict(freq=minmax(r["hp_freq"], 16, 5300), q=minmax(r["hp_q"], 0.5, 10))
    p["comp"] = dict(
        cmp_th=r["cmp_th"], exp_th=r["exp_th"], make_up=r["make_up"],
        lookahead_ms=abs(r["lookahead"]) % COMP_MAX_LOOKAHEAD_MS,
        at=sig(r["at"]), rt=sig(r["rt"]), avg_coef=sig(r["avg_coef"]),
        cmp_ratio=minmax(r["cmp_ratio"], 1, 20), exp_ratio=sig(r["exp_ratio"]),
    )
    p["send"] = sig(r["send"])
    p["delay"] = dict(
        ms=minmax(r["dly_ms"], DELAY_MIN_MS, DELAY_MAX_MS), feedback=sig(r["dly_fb"]),
        gain=sig(r["dly_gain"]),
        lp=dict(freq=minmax(r["dly_lp_freq"], 200, 16000), q=minmax(r["dly_lp_q"], 0.5, 2)),
        odd_pan=sig(r["dly_odd_pan"]), even_pan=sig(r["dly_even_pan"]),
    )
    gamma_max = db2amp(-60.0 / SR / FDN_T60 * FDN_DELAYS.min())
    tri = np.zeros((6, 6))
    tri[np.triu_indices(6, k=1)] = r["fdn_U"]
    p["fdn"] = dict(
        b=r["fdn_b"].reshape(6, 2), c=r["fdn_c"].reshape(2, 6),
        gamma=minmax(r["fdn_gamma"], 0.0, gamma_max),        # (49,) delay-independent
        U=expm(tri - tri.T),                                    # orthogonal 6x6
    )
    p["rev_eq"] = [
        ("peak", dict(gain=r["rev_peq0_gain"], freq=minmax(r["rev_peq0_freq"], 200, 2500), q=minmax(r["rev_peq0_q"], 0.1, 3))),
        ("peak", dict(gain=r["rev_peq1_gain"], freq=minmax(r["rev_peq1_freq"], 600, 7000), q=minmax(r["rev_peq1_q"], 0.1, 3))),
        ("lowshelf", dict(gain=r["rev_ls_gain"], freq=minmax(r["rev_ls_freq"], 30, 450), q=0.707)),
        ("highshelf", dict(gain=r["rev_hs_gain"], freq=minmax(r["rev_hs_freq"], 1500, 16000), q=0.707)),
    ]
    p["pan"] = sig(r["pan"])
    return p


# ---------------------------------------------------------------- design ---
def biquad(kind, freq, q, gain=0.0, sr=SR):
    """RBJ cookbook, identical to modules/functional.py. Returns normalised (b0,b1,b2,a1,a2)."""
    w0 = 2 * math.pi * freq / sr
    c, s = math.cos(w0), math.sin(w0)
    alpha = s / 2 / q
    A = 10 ** (gain / 40)
    if kind == "peak":
        b = [1 + alpha * A, -2 * c, 1 - alpha * A]; a = [1 + alpha / A, -2 * c, 1 - alpha / A]
    elif kind == "lowpass":
        b = [(1 - c) / 2, 1 - c, (1 - c) / 2]; a = [1 + alpha, -2 * c, 1 - alpha]
    elif kind == "highpass":
        b = [(1 + c) / 2, -1 - c, (1 + c) / 2]; a = [1 + alpha, -2 * c, 1 - alpha]
    elif kind == "lowshelf":
        sA = math.sqrt(A)
        b = [A * (A + 1 - (A - 1) * c + 2 * alpha * sA), 2 * A * (A - 1 - (A + 1) * c), A * (A + 1 - (A - 1) * c - 2 * alpha * sA)]
        a = [A + 1 + (A - 1) * c + 2 * alpha * sA, -2 * (A - 1 + (A + 1) * c), A + 1 + (A - 1) * c - 2 * alpha * sA]
    elif kind == "highshelf":
        sA = math.sqrt(A)
        b = [A * (A + 1 + (A - 1) * c + 2 * alpha * sA), -2 * A * (A - 1 + (A + 1) * c), A * (A + 1 + (A - 1) * c - 2 * alpha * sA)]
        a = [A + 1 - (A - 1) * c + 2 * alpha * sA, 2 * (A - 1 - (A + 1) * c), A + 1 - (A - 1) * c - 2 * alpha * sA]
    else:
        raise ValueError(kind)
    a0 = a[0]
    return np.array([b[0] / a0, b[1] / a0, b[2] / a0, a[1] / a0, a[2] / a0])


def pan_gains(p):
    ang = p * math.pi / 2
    return np.array([math.cos(ang), math.sin(ang)]) * math.sqrt(2)


def design(p: dict, sr: int = SR) -> dict:
    """Physical parameters -> DSP coefficients at sample rate `sr`.

    sr=44100 reproduces the DiffVox model exactly. Other rates (e.g. 48000 for the
    FPGA) keep the same Hz / dB / ms / T60 behaviour:
      * biquads re-designed at `sr` with the same frequency, Q and gain
      * one-pole compressor coefficients converted to the same time constants
      * delay length and lookahead converted from ms
      * FDN line lengths scaled to the same durations (997 -> 1085 ... at 48 kHz);
        per-pass decay kept; absorption filters re-designed on the same Hz grid
    """
    k = sr / SR
    retime = lambda c: 1.0 - (1.0 - c) ** (1.0 / k)        # same time constant at new rate
    bq = lambda *a, **kw: biquad(*a, sr=sr, **kw)
    c = {"sr": int(sr)}
    c["peq"] = np.stack([
        bq("peak", p["peq0"]["freq"], p["peq0"]["q"], p["peq0"]["gain"]),
        bq("peak", p["peq1"]["freq"], p["peq1"]["q"], p["peq1"]["gain"]),
        bq("lowshelf", p["ls"]["freq"], p["ls"]["q"], p["ls"]["gain"]),
        bq("highshelf", p["hs"]["freq"], p["hs"]["q"], p["hs"]["gain"]),
        bq("lowpass", p["lp"]["freq"], p["lp"]["q"]),
        bq("highpass", p["hp"]["freq"], p["hp"]["q"]),
    ])
    cp = p["comp"]
    c["comp"] = dict(
        avg_coef=retime(cp["avg_coef"]), at=retime(cp["at"]), rt=retime(cp["rt"]),
        cmp_th=cp["cmp_th"], exp_th=cp["exp_th"],
        cmp_slope=1 - 1 / cp["cmp_ratio"], exp_slope=1 - 1 / cp["exp_ratio"],
        make_up_lin=float(db2amp(cp["make_up"])),
        lookahead_samples=cp["lookahead_ms"] * 0.001 * sr,
    )
    d = p["delay"]
    lp = bq("lowpass", d["lp"]["freq"], d["lp"]["q"])
    c["delay"] = dict(
        n=int(round(sr * d["ms"] * 0.001)),
        fb_biquad=np.concatenate([lp[:3] * d["feedback"], lp[3:]]),
        gain=d["gain"], odd_pan=pan_gains(d["odd_pan"]), even_pan=pan_gains(d["even_pan"]),
    )
    f = p["fdn"]
    gam = f["gamma"][:, None] ** (FDN_DELAYS[None, :] / FDN_DELAYS.min())   # (49,6) per-pass decay
    ntaps = 2 * FDN_NDECAY - 1
    if sr == SR:
        grid, gains = np.linspace(0, 1, FDN_NDECAY), gam
        lines = FDN_DELAYS
    else:   # same Hz grid (0..22050 Hz) mapped onto the new Nyquist, held flat above it
        grid = np.linspace(0, 1, FDN_NDECAY) * min(1.0, (SR / 2) / (sr / 2))
        gains = gam
        if grid[-1] < 1.0:
            grid = np.append(grid, 1.0); gains = np.vstack([gam, gam[-1:]])
        lines = np.round(FDN_DELAYS * k).astype(int)
    firs = np.stack([firwin2(ntaps, grid, gains[:, i], fs=2) for i in range(6)])
    c["fdn"] = dict(b=f["b"], c=f["c"], U=f["U"], firs=firs, delays=lines - ntaps // 2)
    c["rev_eq"] = np.stack([bq(kk, q["freq"], q["q"], q.get("gain", 0.0)) for kk, q in p["rev_eq"]])
    c["send"] = p["send"]
    c["pan"] = pan_gains(p["pan"])
    return c


# ---------------------------------------------------------------- render ---
def _sos(x, bq):
    return lfilter(bq[:3], [1.0, bq[3], bq[4]], x, axis=-1)


def comp_gain(x, cc):
    """Static curve + attack/release smoothing (torchcomp.compexp_gain)."""
    a = cc["avg_coef"]
    e = lfilter([a], [1, a - 1], np.maximum(x * x, 1e-8))
    L = 20 * np.log10(np.sqrt(e))
    g_db = np.minimum(0.0, np.minimum(cc["cmp_slope"] * (cc["cmp_th"] - L),
                                      cc["exp_slope"] * (cc["exp_th"] - L)))
    f = 10 ** (g_db / 20)
    out = np.empty_like(f)
    g = 1.0
    at, rt = cc["at"], cc["rt"]
    for t in range(f.size):
        k = at if f[t] < g else rt
        g = g * (1 - k) + k * f[t]
        out[t] = g
    return out


def lookahead_exact(gain, L):
    """Non-causal truncated-sinc shift used by the torch model (gain[t + L])."""
    left = int(SR * 0.001)
    n = int(SR * (COMP_MAX_LOOKAHEAD_MS + 1) * 0.001) + 1
    j = np.arange(n) - left
    h = np.sinc(j - L)
    padded = np.pad(gain, (left, n - left - 1), mode="edge")
    return np.correlate(padded, h, mode="valid")


def delay_fx(x, dc):
    n = dc["n"]; b0, b1, b2, a1, a2 = dc["fb_biquad"]
    T = x.size
    buf = np.zeros((2, n + 1)); z = np.zeros((2, 2)); y = np.zeros((2, T))
    rp = 0
    for t in range(T):
        out = buf[:, rp].copy()
        y[:, t] = out
        s = z[:, 0] + b0 * out
        z[:, 0] = z[:, 1] + b1 * out - a1 * s
        z[:, 1] = b2 * out - a2 * s
        wp = (rp + n) % (n + 1)
        buf[0, wp] = s[1] + x[t]
        buf[1, wp] = s[0]
        rp = (rp + 1) % (n + 1)
    y *= dc["gain"]
    return dc["odd_pan"][:, None] * y[0] + dc["even_pan"][:, None] * y[1]


def fdn_fx(x2, fc, rev_eq):
    u = fc["b"] @ x2                                      # (6,T)
    firs, D, U = fc["firs"], fc["delays"], fc["U"]
    M, order = firs.shape
    size = D.max() + order
    buf = np.zeros((M, size)); y = np.zeros_like(u)
    rp = 0
    idx = np.arange(order)
    for t in range(u.shape[1]):
        y[:, t] = buf[:, rp]
        taps = buf[:, (rp - idx) % size]                  # (M,order)
        s = np.einsum("mj,mj->m", firs, taps)
        fb = U @ s + u[:, t]
        buf[np.arange(M), (rp + D) % size] = fb
        rp = (rp + 1) % size
    out = fc["c"] @ y
    for bq in rev_eq:
        out = _sos(out, bq)
    return out


def render(x, c, lookahead="exact"):
    """x: mono float array (expected ~-18 LUFS). Returns (2,T).

    lookahead="exact": non-causal, sample-aligned with the torch model.
    lookahead="rt":    causal; output delayed by ceil(L) samples, gain read with
                       linear interpolation (what the firmware does).
    """
    h = x.astype(np.float64)
    for bq in c["peq"]:
        h = _sos(h, bq)
    cc = c["comp"]
    g = comp_gain(h, cc)
    L = cc["lookahead_samples"]
    if lookahead == "exact":
        g = lookahead_exact(g, L)
        h = h * g * cc["make_up_lin"]
    else:
        N = int(math.ceil(L)); fr = N - L
        gd = np.concatenate([[1.0], g[:-1]])
        gi = (1 - fr) * g + fr * gd
        hd = np.concatenate([np.zeros(N), h])[: h.size]
        h = hd * gi * cc["make_up_lin"]
    dly = delay_fx(h, c["delay"])
    rev = fdn_fx(h[None, :] + c["send"] * dly, c["fdn"], c["rev_eq"])
    return c["pan"][:, None] * h + dly + rev


def process(x, theta, lookahead="exact"):
    return render(x, design(decode(theta)), lookahead)
