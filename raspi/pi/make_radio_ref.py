#!/usr/bin/env python3
"""
Build the "old radio" demo setting as a DiffVox parameter vector, and render a
reference with it.

    python pi/make_radio_ref.py --dry demo_audio/voice.wav --out demo_audio/radio
    python pi/make_radio_ref.py --dry demo_audio/voice.wav --out demo_audio/radio --no-delay

The EQ is DiffVox's best fit (all six filters) to the Audacity Filter Curve used for the
demo reference: -30 dB below ~330 Hz, flat 500 Hz-2.2 kHz with +8.5 dB at 1.55 kHz,
-30 dB above ~4.2 kHz. Fit error 0.3 dB RMS / 1.1 dB worst over 150 Hz-8 kHz.
The delay matches Audacity's Delay effect (Regular, 0.5 s, -6 dB per echo): DiffVox
delay 500 ms, feedback 0.5, first echo -6 dB, both echo pans centred. No compression,
no reverb, direct path centred.

Writes:
  <out>_theta.npy    the 130-dim parameter vector (send with pi/arty_link.py --theta)
  <out>_ref.wav      dry file processed with it by the authors' model (DiffVox's own radio reference)
  <out>_eqonly.wav   EQ only: what the FPGA's EQ block will produce
"""
import argparse, math, sys
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "golden"), str(ROOT / "tools"), str(ROOT / "pi")]
import dvx_golden as G   # noqa: E402

RADIO_EQ = dict(              # physical values (Hz, dB, Q)
    peq0_freq=326.66, peq0_gain=-20.74, peq0_q=1.28,
    peq1_freq=1529.99, peq1_gain=10.38, peq1_q=2.94,
    ls_freq=199.0, ls_gain=-30.0,
    hs_freq=2761.36, hs_gain=-30.0,
    lp_freq=2347.98, lp_q=2.84,
    hp_freq=485.24, hp_q=3.83,
)


def logit(p):
    p = min(max(p, 1e-6), 1 - 1e-6)
    return math.log(p / (1 - p))


def inv_minmax(v, lo, hi):
    return logit((v - lo) / (hi - lo))


def radio_theta(delay=True, delay_ms=500.0, echo_db=-6.0):
    import export_coefs as E
    th, _ = E.load_theta(argparse.Namespace(mean=True, preset=None, theta=None))
    th = np.array(th, dtype=np.float64)
    def put(name, val):
        o, n = G.OFFSETS[name]
        th[o:o + n] = val
    e = RADIO_EQ
    put("peq0_gain", e["peq0_gain"]); put("peq0_freq", inv_minmax(e["peq0_freq"], 33, 5400)); put("peq0_q", inv_minmax(e["peq0_q"], 0.2, 20))
    put("peq1_gain", e["peq1_gain"]); put("peq1_freq", inv_minmax(e["peq1_freq"], 200, 17500)); put("peq1_q", inv_minmax(e["peq1_q"], 0.2, 20))
    put("ls_gain", e["ls_gain"]); put("ls_freq", inv_minmax(e["ls_freq"], 30, 200))
    put("hs_gain", e["hs_gain"]); put("hs_freq", inv_minmax(e["hs_freq"], 750, 8300))
    put("lp_freq", inv_minmax(e["lp_freq"], 200, 18000)); put("lp_q", inv_minmax(e["lp_q"], 0.5, 10))
    put("hp_freq", inv_minmax(e["hp_freq"], 16, 5300)); put("hp_q", inv_minmax(e["hp_q"], 0.5, 10))
    # dynamics off: compressor ratio ~1, expander ratio ~1, no make-up, no lookahead
    put("cmp_th", 0.0); put("cmp_ratio", -12.0); put("exp_th", -100.0); put("exp_ratio", 12.0)
    put("make_up", 0.0); put("lookahead", 0.0)
    # delay: Audacity "Regular" echo -> DiffVox ping-pong with both echo pans centred
    g = 10 ** (echo_db / 20)
    put("dly_ms", inv_minmax(delay_ms, G.DELAY_MIN_MS, G.DELAY_MAX_MS))
    put("dly_fb", logit(g)); put("dly_gain", logit(g) if delay else -14.0)
    put("dly_lp_freq", inv_minmax(15990, 200, 16000)); put("dly_lp_q", inv_minmax(0.707, 0.5, 2))
    put("dly_odd_pan", 0.0); put("dly_even_pan", 0.0)
    # no reverb: zero FDN input and output matrices, no send
    put("fdn_b", np.zeros(12)); put("fdn_c", np.zeros(12)); put("send", -14.0)
    put("pan", 0.0)
    return th


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dry", help="dry vocal to render the reference from (optional)")
    ap.add_argument("--out", default="demo_audio/radio")
    ap.add_argument("--no-delay", action="store_true")
    ap.add_argument("--delay-ms", type=float, default=500.0)
    ap.add_argument("--echo-db", type=float, default=-6.0, help="level of each echo relative to the previous")
    a = ap.parse_args()
    out = Path(a.out); out.parent.mkdir(parents=True, exist_ok=True)

    th = radio_theta(not a.no_delay, a.delay_ms, a.echo_db)
    np.save(f"{out}_theta.npy", th)
    p = G.decode(th)
    print(f"radio setting -> {out}_theta.npy")
    print(f"  EQ: HP {p['hp']['freq']:.0f} Hz Q{p['hp']['q']:.2f} | LS {p['ls']['gain']:+.1f} dB @ {p['ls']['freq']:.0f} | "
          f"PK1 {p['peq0']['gain']:+.1f} dB @ {p['peq0']['freq']:.0f} | PK2 {p['peq1']['gain']:+.1f} dB @ {p['peq1']['freq']:.0f} | "
          f"HS {p['hs']['gain']:+.1f} dB @ {p['hs']['freq']:.0f} | LP {p['lp']['freq']:.0f} Hz Q{p['lp']['q']:.2f}")
    print(f"  delay {p['delay']['ms']:.0f} ms, feedback {p['delay']['feedback']:.2f}, first echo "
          f"{20*math.log10(max(p['delay']['gain'],1e-9)):+.1f} dB | compressor ratio {p['comp']['cmp_ratio']:.2f} | "
          f"reverb send {p['send']:.5f}, |fdn_c| {np.abs(p['fdn']['c']).max():.1f}")

    if a.dry:
        import torch, yaml
        from scipy.io import wavfile
        from scipy.signal import lfilter
        from match import load_wav, normalise, SR
        import torch_ref as T
        from hydra.utils import instantiate
        dry, _ = normalise(load_wav(a.dry, mono=True))
        r = T.load(config="presets/fx_config.yaml")
        fx = instantiate(yaml.safe_load(open(T.DIFFVOX / "presets/fx_config.yaml"))["model"]).eval()
        with torch.no_grad():
            y = torch.func.functional_call(fx, r["to_sd"](torch.tensor(th, dtype=torch.float32)),
                                           torch.from_numpy(dry.T.copy()).float()[None])[0].numpy().T
        tail = np.zeros((int(SR * 3), 2))          # let the echoes ring out
        if not a.no_delay:
            with torch.no_grad():
                yt = torch.func.functional_call(fx, r["to_sd"](torch.tensor(th, dtype=torch.float32)),
                                                torch.from_numpy(np.r_[dry, np.zeros((len(tail), 1))].T.copy()).float()[None])[0].numpy().T
            y = yt
        y = y / max(1.0, np.abs(y).max())
        wavfile.write(f"{out}_ref.wav", SR, y.astype(np.float32))
        c = G.design(p)
        e = dry[:, 0].copy()
        for bq in c["peq"]:
            e = lfilter(bq[:3], [1, bq[3], bq[4]], e)
        e = e / max(1.0, np.abs(e).max())
        wavfile.write(f"{out}_eqonly.wav", SR, np.repeat(e[:, None], 2, 1).astype(np.float32))
        print(f"rendered {out}_ref.wav (full radio) and {out}_eqonly.wav (EQ only)")


if __name__ == "__main__":
    main()
