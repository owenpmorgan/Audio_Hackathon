#!/usr/bin/env python3
"""
Make a synthetic dry/reference pair for testing pi/match.py without recordings.

    python pi/make_test_wavs.py --preset 37 --out test_audio

dry.wav : synthetic vocal-like signal (mono, 8 s)
ref.wav : a *different* synthetic phrase processed with DiffVox preset N (stereo),
          i.e. a reference whose "true" settings are known.
Real vocals are much better for judging sound; this only checks the pipeline runs.
"""
import argparse, sys
from pathlib import Path
import numpy as np, torch
from scipy.io import wavfile
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "golden")]
import torch_ref as T
from testsig import test_signal

ap = argparse.ArgumentParser(); ap.add_argument("--preset", type=int, default=37); ap.add_argument("--out", default="test_audio")
a = ap.parse_args()
out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
dry = test_signal(8.0, seed=11)
other = test_signal(8.0, seed=12)
r = T.load(config="presets/fx_config.yaml")
fx = T.set_params(r, r["presets"][a.preset]).eval()
with torch.no_grad():
    wet = fx(torch.from_numpy(other)[None, None])[0].numpy().T
wet /= max(1.0, np.abs(wet).max())
wavfile.write(out / "dry.wav", 44100, dry.astype(np.float32))
wavfile.write(out / "ref.wav", 44100, wet.astype(np.float32))
np.save(out / "true_theta.npy", r["presets"][a.preset])
print(f"wrote {out}/dry.wav, {out}/ref.wav (preset {a.preset}), {out}/true_theta.npy")
