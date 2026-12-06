"""Deterministic synthetic vocal-like test signal (numpy only)."""
import numpy as np
import dvx_golden as G


def test_signal(sec=3.0, seed=0):
    rng = np.random.default_rng(seed)
    n = int(G.SR * sec)
    t = np.arange(n) / G.SR
    # voiced-ish: harmonics with vibrato + noise bursts + syllable envelope
    f0 = 180 * (1 + 0.02 * np.sin(2 * np.pi * 5 * t))
    ph = 2 * np.pi * np.cumsum(f0) / G.SR
    tone = sum(np.sin(k * ph) / k for k in range(1, 15))
    env = np.clip(np.sin(2 * np.pi * 1.7 * t), 0, None) ** 0.5
    x = 0.25 * env * tone + 0.03 * rng.standard_normal(n) * (env > 0.2)
    x[int(0.7 * n):] *= 0.05          # quiet tail to exercise expander + reverb tail
    return x.astype(np.float32)
