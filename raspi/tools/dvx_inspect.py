#!/usr/bin/env python3
"""
Decode a coefficient bank back into readable settings, by analysing the
coefficients themselves (filter responses, time constants, reverb decay), not by
trusting the numbers that produced them.

    python tools/dvx_inspect.py results/run1/bank_best.bin
    python tools/dvx_inspect.py results/run1/bank_best.bin --theta results/run1/theta_best.npy
    python tools/dvx_inspect.py readback.bin --against results/run1/bank_best.bin
    python tools/dvx_inspect.py extreme_refs/theta_p030.npy        # true settings of a preset

--theta   : recompute the bank from the raw parameters and require a byte-identical match,
            and show the intended settings next to the decoded ones
--against : byte-compare two banks (e.g. what was sent vs what the FPGA read back)
"""
import argparse, math, sys
from pathlib import Path
import numpy as np
from scipy.signal import freqz

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "golden")]
import dvx_bank as B  # noqa: E402


def _resp(bq, sr, f):
    _, h = freqz(bq[:3], [1.0, bq[3], bq[4]], worN=f, fs=sr)
    return 20 * np.log10(np.abs(h) + 1e-12)


def _grid(sr):
    return np.geomspace(10, sr / 2 * 0.98, 2000)


def peak_info(bq, sr):
    f = _grid(sr); r = _resp(bq, sr, f); i = int(np.argmax(np.abs(r)))
    return f"{r[i]:+6.2f} dB at {f[i]:7.0f} Hz"


def shelf_info(bq, sr, high):
    f = np.array([10.0, sr / 2 * 0.98]); r = _resp(bq, sr, f)
    return f"{(r[1] if high else r[0]):+6.2f} dB {'above' if high else 'below'} the corner"


def cutoff_info(bq, sr, kind, scale=1.0):
    b = np.array(bq, float); b[:3] /= scale
    f = _grid(sr); r = _resp(b, sr, f)
    ref = r[0] if kind == "lp" else r[-1]
    below = np.where(r < ref - 3.0)[0]
    if below.size == 0:
        fc = "none"
    else:
        fc = f"{f[below[0]]:7.0f} Hz" if kind == "lp" else f"{f[below[-1]]:7.0f} Hz"
    return f"-3 dB at {fc}, peak {r.max() - ref:+5.2f} dB"


def coef_ms(c, sr):
    return -2200.0 / (sr * math.log(1.0 - c)) if 0 < c < 1 else float("nan")


def pan_pos(lr):
    return math.degrees(math.atan2(lr[1], lr[0])) / 90 * 200 - 100     # -100 = hard left


def describe(d: dict) -> list:
    sr = d["sample_rate"]; L = []
    L.append(f"sample rate          {sr} Hz")
    L.append("main EQ")
    L.append(f"  peq0 (peak)        {peak_info(d['peq0'], sr)}")
    L.append(f"  peq1 (peak)        {peak_info(d['peq1'], sr)}")
    L.append(f"  low shelf          {shelf_info(d['peq2'], sr, False)}")
    L.append(f"  high shelf         {shelf_info(d['peq3'], sr, True)}")
    L.append(f"  low-pass           {cutoff_info(d['peq4'], sr, 'lp')}")
    L.append(f"  high-pass          {cutoff_info(d['peq5'], sr, 'hp')}")
    ratio = 1 / (1 - d["comp_cmp_slope"]) if d["comp_cmp_slope"] < 1 else float("inf")
    eratio = 1 / (1 - d["comp_exp_slope"])
    L.append("compressor / expander")
    L.append(f"  compressor         threshold {d['comp_cmp_th']:6.1f} dB, ratio {ratio:5.2f}:1")
    L.append(f"  expander           threshold {d['comp_exp_th']:6.1f} dB, ratio {eratio:5.2f}:1")
    L.append(f"  attack / release   {coef_ms(d['comp_attack'], sr):6.1f} ms / {coef_ms(d['comp_release'], sr):6.1f} ms "
             f"(detector {coef_ms(d['comp_avg_coef'], sr):.2f} ms)")
    L.append(f"  make-up / look-ahead {20*math.log10(d['comp_make_up']):+5.2f} dB / {d['comp_lookahead']/sr*1000:.2f} ms")
    fb = d["delay_fb"]; feedback = (fb[0] + fb[1] + fb[2]) / (1 + fb[3] + fb[4])
    L.append("ping-pong delay")
    L.append(f"  time               {d['delay_n']/sr*1000:7.1f} ms ({d['delay_n']} samples)")
    L.append(f"  feedback           {feedback:5.3f}  (repeat filter {cutoff_info(fb, sr, 'lp', scale=feedback)})")
    L.append(f"  level              {20*math.log10(max(d['delay_gain'],1e-9)):+6.1f} dB, "
             f"odd echoes pan {pan_pos(d['delay_odd_pan']):+5.0f}, even {pan_pos(d['delay_even_pan']):+5.0f}")
    firs = d["fdn_fir"].reshape(6, 97); lines = np.array(d["fdn_delay"]) + 48
    t60 = []
    for f_hz in (0.0, 4000.0):
        g = np.array([abs(np.sum(firs[i] * np.exp(-2j * np.pi * f_hz / sr * np.arange(97)))) for i in range(6)])
        t = [-3 * (lines[i] / sr) / math.log10(g[i]) if 0 < g[i] < 1 else float("inf") for i in range(6)]
        t60.append(np.median(t))
    U = d["fdn_U"].reshape(6, 6)
    L.append("reverb (FDN)")
    L.append(f"  line lengths       {', '.join(str(x) for x in lines)} samples")
    L.append(f"  decay T60          {t60[0]:5.2f} s at DC, {t60[1]:5.2f} s at 4 kHz")
    L.append(f"  send from delay    {d['send']:5.3f};  U orthogonality error {np.abs(U @ U.T - np.eye(6)).max():.1e}")
    names = ["rev peak 0", "rev peak 1", "rev low shelf", "rev high shelf"]
    for i, nm in enumerate(names):
        q = d[f"rev_eq{i}"]
        info = peak_info(q, sr) if i < 2 else shelf_info(q, sr, i == 3)
        L.append(f"  {nm:18s} {info}")
    L.append(f"direct path pan      {pan_pos(d['pan']):+5.0f}  (L {d['pan'][0]:.3f}, R {d['pan'][1]:.3f})")
    return L


def intended(theta, sr):
    import dvx_golden as G
    p = G.decode(theta)
    return [
        f"peq0 {p['peq0']['gain']:+.2f} dB @ {p['peq0']['freq']:.0f} Hz Q {p['peq0']['q']:.2f}; "
        f"peq1 {p['peq1']['gain']:+.2f} dB @ {p['peq1']['freq']:.0f} Hz Q {p['peq1']['q']:.2f}",
        f"low shelf {p['ls']['gain']:+.2f} dB @ {p['ls']['freq']:.0f} Hz; high shelf {p['hs']['gain']:+.2f} dB @ {p['hs']['freq']:.0f} Hz",
        f"low-pass {p['lp']['freq']:.0f} Hz Q {p['lp']['q']:.2f}; high-pass {p['hp']['freq']:.0f} Hz Q {p['hp']['q']:.2f}",
        f"compressor {p['comp']['cmp_th']:.1f} dB {p['comp']['cmp_ratio']:.2f}:1; expander {p['comp']['exp_th']:.1f} dB",
        f"delay {p['delay']['ms']:.1f} ms, feedback {p['delay']['feedback']:.3f}, level {20*math.log10(max(p['delay']['gain'],1e-9)):+.1f} dB, "
        f"repeat LPF {p['delay']['lp']['freq']:.0f} Hz",
        f"reverb send {p['send']:.3f}; direct pan {p['pan']*200-100:+.0f}",
    ]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bank", help="bank .bin, or a raw-parameter .npy (designed at --sr and shown)")
    ap.add_argument("--sr", type=int, default=44100, help="sample rate when the input is a .npy")
    ap.add_argument("--theta", help="raw 130-dim parameters (.npy) the bank should come from")
    ap.add_argument("--against", help="another bank to byte-compare with")
    a = ap.parse_args()
    if a.bank.endswith(".npy"):
        import dvx_golden as G
        th0 = np.load(a.bank).astype(np.float64).ravel()
        blob = B.pack(G.design(G.decode(th0), a.sr))
        if not a.theta:
            a.theta = a.bank
    else:
        blob = Path(a.bank).read_bytes()
    d = B.unpack(blob)
    print(f"== {a.bank}: {len(blob)} bytes, bank v{B.BANK_VERSION}")
    print("\n".join(describe(d)))
    ok = True
    if a.theta:
        import dvx_golden as G
        th = np.load(a.theta).astype(np.float64).ravel()
        exp = B.pack(G.design(G.decode(th), d["sample_rate"]))
        same = exp == blob
        ok &= same
        print(f"\n== recomputed from {a.theta} at {d['sample_rate']} Hz: {'IDENTICAL' if same else 'DIFFERENT'}")
        print("intended settings (from the raw parameters):")
        print("  " + "\n  ".join(intended(th, d["sample_rate"])))
    if a.against:
        other = Path(a.against).read_bytes()
        same = other == blob
        ok &= same
        if same:
            print(f"\n== byte-identical to {a.against}")
        else:
            diffs = [i for i, (x, y) in enumerate(zip(blob, other)) if x != y]
            print(f"\n== DIFFERS from {a.against}: {len(diffs)} bytes differ, first at offset {diffs[0] if diffs else len(blob)}")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
