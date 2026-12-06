#!/usr/bin/env python3
"""
Generate Overgrow's built-in test sounds so the plugin works out of the box.

    Sounds/oneshots/generated/  sine pings, a water drop, a twig snap
    Sounds/beds/generated/      filtered-noise beds: wind, surf, rain

Files are written with some leading/trailing silence and at different levels
on purpose, to exercise the loader's auto-trim and normalisation.

Requires numpy and scipy. Deterministic (fixed seed).
Usage: python3 tools/generate_test_sounds.py [Sounds folder]
"""

import struct
import sys
from pathlib import Path

import numpy as np
from scipy import signal

RATE = 48000
rng = np.random.default_rng(20261205)


def write_wav(path: Path, audio: np.ndarray, rate: int = RATE) -> None:
    """Write float audio (frames,) or (frames, channels) as 24-bit PCM WAV."""
    if audio.ndim == 1:
        audio = audio[:, None]
    frames, channels = audio.shape
    pcm = np.clip(np.round(audio * 8388607.0), -8388608, 8388607).astype(np.int32)
    raw = pcm.astype("<i4").view(np.uint8).reshape(-1, 4)[:, :3].tobytes()

    block_align = channels * 3
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(raw)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, channels, rate, rate * block_align, block_align, 24))
        f.write(b"data" + struct.pack("<I", len(raw)) + raw)
    print(f"  {path.relative_to(path.parents[2])}  {frames / rate:5.2f}s  {channels}ch")


def pad(audio: np.ndarray, lead: float, tail: float) -> np.ndarray:
    shape_lead = (int(lead * RATE),) + audio.shape[1:]
    shape_tail = (int(tail * RATE),) + audio.shape[1:]
    return np.concatenate([np.zeros(shape_lead), audio, np.zeros(shape_tail)])


def t_axis(seconds: float) -> np.ndarray:
    return np.arange(int(seconds * RATE)) / RATE


# --- One-shots ------------------------------------------------------------------

def ping(freq: float, seconds: float, partials, decay: float, level: float) -> np.ndarray:
    """Struck glass/kalimba-like ping: a few (slightly inharmonic) decaying partials."""
    t = t_axis(seconds)
    out = np.zeros_like(t)
    for ratio, amp, decay_scale in partials:
        out += amp * np.exp(-t / (decay * decay_scale)) * np.sin(2 * np.pi * freq * ratio * t)
    attack = np.minimum(1.0, t / 0.002)
    return level * attack * out / np.max(np.abs(out))


def water_drop(seconds: float = 0.45, level: float = 0.3) -> np.ndarray:
    """Sine with a fast upward pitch glide: the classic 'bloop'."""
    t = t_axis(seconds)
    freq = 700 + 1300 * (1 - np.exp(-t / 0.035))
    phase = 2 * np.pi * np.cumsum(freq) / RATE
    env = np.exp(-t / 0.06) * np.minimum(1.0, t / 0.001)
    return level * env * np.sin(phase)


def twig_snap(seconds: float = 0.35, level: float = 0.5) -> np.ndarray:
    """Band-passed noise crackles."""
    t = t_axis(seconds)
    noise = rng.standard_normal(t.size)
    crackle = np.zeros_like(t)
    for onset in (0.0, 0.012, 0.031, 0.05):
        start = int(onset * RATE)
        crackle[start:] += np.exp(-(t[: t.size - start]) / 0.008) * (0.5 + rng.random())
    sos = signal.butter(2, [1800, 6500], btype="bandpass", fs=RATE, output="sos")
    out = signal.sosfilt(sos, noise * crackle)
    return level * out / np.max(np.abs(out))


# --- Beds -------------------------------------------------------------------------

def slow_lfo(seconds: float, rate_hz: float, depth: float, smooth_hz: float = 0.5) -> np.ndarray:
    """Random, smooth modulation in [1 - depth, 1]."""
    n = int(seconds * RATE)
    points = max(4, int(seconds * rate_hz) + 2)
    control = rng.random(points)
    x = np.linspace(0, points - 1, n)
    curve = np.interp(x, np.arange(points), control)
    sos = signal.butter(1, smooth_hz, fs=RATE, output="sos")
    curve = signal.sosfiltfilt(sos, curve)
    curve = (curve - curve.min()) / max(1e-9, np.ptp(curve))
    return 1 - depth + depth * curve


def stereo_noise(seconds: float) -> np.ndarray:
    return rng.standard_normal((int(seconds * RATE), 2))


def wind(seconds: float = 24.0, level: float = 0.12) -> np.ndarray:
    """Band-passed noise whose centre frequency and level drift slowly (gusts)."""
    noise = stereo_noise(seconds)
    out = np.zeros_like(noise)
    gust = slow_lfo(seconds, 0.4, 0.8)
    # Sweep the band by crossfading three fixed bands.
    bands = [(150, 500), (400, 1200), (900, 2500)]
    position = slow_lfo(seconds, 0.25, 1.0) * (len(bands) - 1)
    for i, (lo, hi) in enumerate(bands):
        sos = signal.butter(2, [lo, hi], btype="bandpass", fs=RATE, output="sos")
        weight = np.clip(1 - np.abs(position - i), 0, 1)[:, None]
        out += signal.sosfilt(sos, noise, axis=0) * weight
    out *= gust[:, None]
    return level * out / np.max(np.abs(out))


def surf(seconds: float = 24.0, level: float = 0.2) -> np.ndarray:
    """Low-passed noise with slow wave swells (~7 s period)."""
    noise = stereo_noise(seconds)
    sos = signal.butter(2, 900, btype="lowpass", fs=RATE, output="sos")
    out = signal.sosfilt(sos, noise, axis=0)
    t = t_axis(seconds)
    swell = 0.35 + 0.65 * (0.5 - 0.5 * np.cos(2 * np.pi * t / 7.0)) ** 2
    hiss_sos = signal.butter(2, 3000, btype="highpass", fs=RATE, output="sos")
    hiss = signal.sosfilt(hiss_sos, noise, axis=0) * (swell ** 3)[:, None] * 0.3
    out = out * swell[:, None] + hiss
    return level * out / np.max(np.abs(out))


def rain(seconds: float = 24.0, level: float = 0.15) -> np.ndarray:
    """Soft high-passed noise bed plus sparse droplet ticks."""
    n = int(seconds * RATE)
    noise = stereo_noise(seconds)
    sos = signal.butter(2, [2000, 9000], btype="bandpass", fs=RATE, output="sos")
    bed = signal.sosfilt(sos, noise, axis=0) * 0.25
    ticks = np.zeros((n, 2))
    for _ in range(int(seconds * 35)):
        pos = rng.integers(0, n - 600)
        ch = rng.integers(0, 2)
        length = 400
        env = np.exp(-np.arange(length) / 40.0) * rng.uniform(0.2, 1.0)
        ticks[pos : pos + length, ch] += env * rng.standard_normal(length)
    tick_sos = signal.butter(2, [1500, 7000], btype="bandpass", fs=RATE, output="sos")
    out = bed + signal.sosfilt(tick_sos, ticks, axis=0)
    return level * out / np.max(np.abs(out))


def main() -> None:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "Sounds"
    shots = root / "oneshots" / "generated"
    beds = root / "beds" / "generated"
    shots.mkdir(parents=True, exist_ok=True)
    beds.mkdir(parents=True, exist_ok=True)

    glass = [(1.0, 1.0, 1.0), (2.76, 0.35, 0.45), (5.40, 0.12, 0.25)]
    kalimba = [(1.0, 1.0, 1.0), (3.01, 0.25, 0.3), (6.2, 0.08, 0.15)]
    bell = [(1.0, 1.0, 1.0), (2.0, 0.4, 0.6), (2.92, 0.3, 0.5), (4.16, 0.12, 0.3)]

    print("One-shots:")
    write_wav(shots / "ping_glass_A5.wav", pad(ping(880.0, 1.6, glass, 0.45, 0.25), 0.15, 0.4))
    write_wav(shots / "ping_glass_E6.wav", pad(ping(1318.5, 1.2, glass, 0.35, 0.6), 0.05, 0.3))
    write_wav(shots / "ping_kalimba_D5.wav", pad(ping(587.3, 1.4, kalimba, 0.3, 0.08), 0.3, 0.2))
    write_wav(shots / "ping_bell_G4.wav", pad(ping(392.0, 2.5, bell, 0.7, 0.4), 0.02, 0.5))
    write_wav(shots / "water_drop.wav", pad(water_drop(), 0.1, 0.3))
    write_wav(shots / "twig_snap.wav", pad(twig_snap(), 0.2, 0.2))

    print("Beds:")
    write_wav(beds / "noise_wind.wav", pad(wind(), 0.5, 0.8))
    write_wav(beds / "noise_surf.wav", pad(surf(), 0.3, 0.5))
    write_wav(beds / "noise_rain.wav", pad(rain(), 0.2, 0.2))


if __name__ == "__main__":
    main()
