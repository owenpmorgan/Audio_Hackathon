#!/usr/bin/env python3
"""
Find the most extreme DiffVox presets for a demo reference, and render them.

    python pi/find_extreme_refs.py --dry demo_audio/anchor.wav --out extreme_refs --top 5

Each of the 365 presets is applied to a short excerpt of the dry vocal (authors'
model) and scored by how much it changes the sound:
  * change   : MFCC fingerprint distance from the dry vocal (mid channel), degrees
  * width    : side/mid energy of the result, dB (echoes and reverb spread in stereo)
  * wet      : energy of delay + reverb returns relative to the direct path, dB
Scores are standardised and summed. The top N are rendered in full as stereo
references, with their true settings saved alongside, so a matching run can be
checked against ground truth:
    extreme_refs/ref_p123.wav, extreme_refs/theta_p123.npy, extreme_refs/ranking.csv
"""
import argparse, copy, csv, math, sys, time
from pathlib import Path
import numpy as np, torch, yaml
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "pi"), str(ROOT / "golden"), str(ROOT / "tools")]
from match import load_wav, normalise, SR      # noqa: E402  (also sets up DiffVox imports)
import torch_ref as T                          # noqa: E402
from hydra.utils import instantiate            # noqa: E402
import encoders                                # noqa: E402
import dvx_golden as G                         # noqa: E402


def eq_curve(th, sr=SR):
    from scipy.signal import freqz
    c = G.design(G.decode(th), sr)
    f = np.geomspace(150, 12000, 300)          # vocal range: what you hear on a voice
    H = np.zeros_like(f)
    for bq in c["peq"]:
        _, h = freqz(bq[:3], [1, bq[3], bq[4]], worN=f, fs=sr); H += 20 * np.log10(np.abs(h) + 1e-12)
    return f, H


def render_refs(rows, a, out, r, dry, presets):
    fx_full = instantiate(yaml.safe_load(open(T.DIFFVOX / "presets/fx_config.yaml"))["model"]).eval()
    xf = torch.from_numpy(dry.T.copy()).float()[None]
    for row in rows[: a.top]:
        i = row["preset"]
        with torch.no_grad():
            y = torch.func.functional_call(fx_full, r["to_sd"](torch.tensor(presets[i], dtype=torch.float32)), xf)[0].numpy().T
        y = y / max(1.0, np.abs(y).max())
        wavfile.write(out / f"ref_p{i:03d}.wav", SR, y.astype(np.float32))
        np.save(out / f"theta_p{i:03d}.npy", presets[i])
        # EQ-only version: what the FPGA (EQ block only) can reproduce today
        th = presets[i]; c = G.design(G.decode(th))
        from scipy.signal import lfilter
        e = dry[:, 0].copy()
        for bq in c["peq"]:
            e = lfilter(bq[:3], [1, bq[3], bq[4]], e)
        e = e / max(1.0, np.abs(e).max())
        wavfile.write(out / f"eqonly_p{i:03d}.wav", SR, np.repeat(e[:, None], 2, 1).astype(np.float32))
    wavfile.write(out / "dry.wav", SR, (dry / max(1.0, np.abs(dry).max())).astype(np.float32))


def rank_eq(presets, a, out, r, dry):
    rows = []
    for i, th in enumerate(presets):
        f, H = eq_curve(th)
        p = G.decode(th)
        rows.append(dict(preset=i, score=float(np.sqrt(np.mean(H ** 2)) + 0.5 * np.max(np.abs(H))),
                         rms_db=float(np.sqrt(np.mean(H ** 2))), max_db=float(np.max(np.abs(H))),
                         at_hz=float(f[np.argmax(np.abs(H))]),
                         pk1=f"{p['peq0']['gain']:+.1f}dB@{p['peq0']['freq']:.0f}", pk2=f"{p['peq1']['gain']:+.1f}dB@{p['peq1']['freq']:.0f}",
                         ls=round(p["ls"]["gain"], 1), hs=round(p["hs"]["gain"], 1),
                         hp_hz=round(p["hp"]["freq"]), lp_hz=round(p["lp"]["freq"])))
    rows.sort(key=lambda r_: -r_["score"])
    with open(out / "ranking_eq.csv", "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0])); w.writeheader(); w.writerows(rows)
    print(f"most extreme main-EQ curves (of {len(rows)} presets):")
    print(" rank preset  rms dB  max dB  at Hz |  peak 1          peak 2          low-sh  hi-sh   HP Hz  LP Hz")
    for k, row in enumerate(rows[: max(10, a.top)]):
        print(f" {k + 1:4d}  {row['preset']:5d}  {row['rms_db']:6.1f}  {row['max_db']:6.1f}  {row['at_hz']:5.0f} | "
              f"{row['pk1']:15s} {row['pk2']:15s} {row['ls']:+6.1f}  {row['hs']:+6.1f}  {row['hp_hz']:5d}  {row['lp_hz']:5d}")
    render_refs(rows, a, out, r, dry, presets)
    print(f"\nrendered top {a.top} -> {out}/ref_pNNN.wav (full effects), {out}/eqonly_pNNN.wav (EQ only, what the FPGA "
          f"plays today), {out}/dry.wav; true settings in theta_pNNN.npy")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dry", required=True)
    ap.add_argument("--out", default="extreme_refs")
    ap.add_argument("--top", type=int, default=5)
    ap.add_argument("--seconds", type=float, default=5.0, help="excerpt length used for ranking")
    ap.add_argument("--limit", type=int, default=0, help="only score the first N presets (quick test)")
    ap.add_argument("--rank", default="all", choices=["all", "eq"],
                    help="all = whole chain (renders every preset); eq = main EQ only (instant; use while the FPGA has only the EQ)")
    a = ap.parse_args()
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)

    r = T.load(config="presets/fx_config.yaml")
    cfg = copy.deepcopy(yaml.safe_load(open(T.DIFFVOX / "presets/fx_config.yaml")))
    cfg["model"]["_args_"][7]["_args_"][1]["ir_duration"] = 4          # faster reverb for ranking
    fx_fast = instantiate(cfg["model"]).eval()
    presets = r["presets"][: a.limit or None]
    emb = encoders.build("mfcc")

    dry, _ = normalise(load_wav(a.dry, mono=True))
    if a.rank == "eq":
        rank_eq(presets, a, out, r, dry)
        return
    n = min(dry.shape[0], int(SR * a.seconds))
    # use the loudest excerpt of the requested length
    if dry.shape[0] > n:
        hop = SR // 4
        starts = range(0, dry.shape[0] - n + 1, hop)
        s0 = max(starts, key=lambda s: float(np.mean(dry[s:s + n] ** 2)))
    else:
        s0 = 0
    x = torch.from_numpy(dry[s0:s0 + n].T.copy()).float()[None]          # (1,1,n)

    def fp(y):                                                           # loudness-normalised fingerprint
        y = y / y.abs().max().clamp_min(1e-9)
        return emb(y)

    with torch.no_grad():
        dm, _ = fp(x.expand(-1, 2, -1))
    cap = {}
    fx_fast[6].register_forward_hook(lambda mod, inp, outp: cap.__setitem__("s", outp))   # after EQ + compressor
    rows = []
    t0 = time.perf_counter()
    for i, th in enumerate(presets):
        sd = r["to_sd"](torch.tensor(th, dtype=torch.float32))
        with torch.no_grad():
            y = torch.func.functional_call(fx_fast, sd, x)               # (1,2,n)
            m, _ = fp(y)
        change = math.degrees(math.acos(float((m @ dm.T).clamp(-1, 1))))
        yy = y[0].numpy()
        mid, side = yy[0] + yy[1], yy[0] - yy[1]
        width = 10 * math.log10((np.mean(side ** 2) + 1e-12) / (np.mean(mid ** 2) + 1e-12))
        p = G.decode(th)
        direct = G.pan_gains(p["pan"])[:, None] * cap["s"][0, 0].numpy()[None, :]    # direct path = pan * s
        wet = 10 * math.log10((np.mean((yy - direct) ** 2) + 1e-12) / (np.mean(direct ** 2) + 1e-12))
        rows.append(dict(preset=i, change=change, width=width, wet=wet,
                         delay_ms=p["delay"]["ms"], delay_db=20 * math.log10(max(p["delay"]["gain"], 1e-9)),
                         feedback=p["delay"]["feedback"], send=p["send"], ratio=p["comp"]["cmp_ratio"],
                         hs_db=p["hs"]["gain"], ls_db=p["ls"]["gain"], hp_hz=p["hp"]["freq"]))
        if i % 25 == 0:
            el = time.perf_counter() - t0
            print(f"  scored {i + 1}/{len(presets)} presets ({el / (i + 1):.2f} s each)", flush=True)

    keys = ["change", "width", "wet"]
    Z = np.array([[row[k] for k in keys] for row in rows])
    Z = (Z - Z.mean(0)) / (Z.std(0) + 1e-9)
    for row, z in zip(rows, Z):
        row["score"] = float(z.sum())
    rows.sort(key=lambda r_: -r_["score"])
    with open(out / "ranking.csv", "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0])); w.writeheader(); w.writerows(rows)

    print(f"\nmost extreme presets (of {len(rows)}), for dry file {a.dry}:")
    print(" rank preset  score  change°  width dB  wet dB | delay ms  level dB  fb    send  ratio  hi-shelf dB")
    for k, row in enumerate(rows[: max(10, a.top)]):
        print(f" {k + 1:4d}  {row['preset']:5d}  {row['score']:5.2f}  {row['change']:6.1f}  {row['width']:8.1f}  {row['wet']:6.1f} |"
              f" {row['delay_ms']:7.0f}  {row['delay_db']:8.1f}  {row['feedback']:4.2f}  {row['send']:4.2f}  {row['ratio']:5.1f}  {row['hs_db']:+6.1f}")

    render_refs(rows, a, out, r, dry, presets)
    print(f"\nrendered top {a.top} -> {out}/ref_pNNN.wav (full effects), eqonly_pNNN.wav (EQ only), dry.wav; "
          f"true settings in theta_pNNN.npy; ranking -> {out}/ranking.csv")


if __name__ == "__main__":
    main()
