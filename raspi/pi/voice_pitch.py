#!/usr/bin/env python3
"""Median singing pitch of WAV files, highest first.  Usage: python3 pi/voice_pitch.py demo_audio/anchor_*.wav"""
import sys
from math import gcd
import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

def median_f0(path, sr=16000):
    r, x = wavfile.read(path)
    x = x.astype(np.float64); x = x.mean(1) if x.ndim == 2 else x
    g = gcd(r, sr); x = resample_poly(x, sr // g, r // g)
    n, hop = int(0.04 * sr), int(0.01 * sr)
    frames = np.lib.stride_tricks.sliding_window_view(x, n)[::hop]
    e = (frames ** 2).mean(1); frames = frames[e > e.max() * 10 ** (-35 / 10)]   # voiced/loud frames only
    lo, hi = sr // 500, sr // 70                                                   # 70-500 Hz
    f0 = []
    for f in frames:
        f = f - f.mean(); ac = np.correlate(f, f, "full")[n - 1:]
        if ac[0] <= 0: continue
        ac = ac / ac[0]; k = lo + int(np.argmax(ac[lo:hi]))
        if ac[k] > 0.5: f0.append(sr / k)
    return (float(np.median(f0)) if f0 else float("nan")), len(f0)

res = sorted(((median_f0(p), p) for p in sys.argv[1:]), key=lambda t: -np.nan_to_num(t[0][0]))
for (f0, nv), p in res:
    note = "high / bright - good for hearing EQ" if f0 > 220 else ("mid" if f0 > 150 else "low")
    print(f"{f0:6.0f} Hz  {p:40s} {note}")
