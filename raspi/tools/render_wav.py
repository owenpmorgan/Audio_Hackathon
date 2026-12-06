#!/usr/bin/env python3
"""
Listen to the chain: process a WAV through the C library (and optionally the
golden model) with a DiffVox preset.

    python tools/render_wav.py my_dry_vocal.wav out.wav                 # prior-mean preset
    python tools/render_wav.py my_dry_vocal.wav out.wav --preset 37
    python tools/render_wav.py my_dry_vocal.wav out.wav --blob build/x.dvx
    python tools/render_wav.py my_dry_vocal.wav out.wav --golden        # numpy model instead of C

Input: any WAV (mono or stereo, any rate). It is mixed to mono, resampled to
44.1 kHz and normalised to about -18 dBFS RMS (stand-in for -18 LUFS, which the
presets assume). Output: 44.1 kHz stereo 24-bit-safe float WAV.
Requires build/dvx_render (run `make`) unless --golden is used.
"""
import argparse, subprocess, sys, tempfile
from math import gcd
from pathlib import Path
import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "golden"), str(ROOT / "tools")]
import dvx_golden as G  # noqa: E402
import export_coefs as E  # noqa: E402


def load_mono(path):
    sr, x = wavfile.read(path)
    if x.dtype.kind == "i":
        x = x / float(np.iinfo(x.dtype).max)
    elif x.dtype.kind == "u":
        x = (x - 128) / 128.0
    x = x.astype(np.float64)
    if x.ndim == 2:
        x = x.mean(1)
    if sr != G.SR:
        g = gcd(sr, G.SR)
        x = resample_poly(x, G.SR // g, sr // g)
    rms = np.sqrt(np.mean(x ** 2)) + 1e-12
    return x * (10 ** (-18 / 20) / rms)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inp"); ap.add_argument("out")
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--preset", type=int)
    src.add_argument("--blob")
    ap.add_argument("--golden", action="store_true", help="render with the numpy model (no C build needed)")
    ap.add_argument("--exe", default=str(ROOT / "build" / "dvx_render"))
    a = ap.parse_args()

    x = load_mono(a.inp)
    if a.blob:
        blob = Path(a.blob).read_bytes()
        if a.golden:
            sys.exit("--golden needs --preset or the default mean (blobs hold coefficients, not theta)")
    else:
        ns = argparse.Namespace(mean=a.preset is None, preset=a.preset, theta=None)
        theta, desc = E.load_theta(ns)
        coefs = G.design(G.decode(theta))
        blob = E.pack(coefs)
        print("preset:", desc)

    if a.golden:
        y = G.render(x, coefs, "rt")
    else:
        tmp = Path(tempfile.mkdtemp())
        (tmp / "k.dvx").write_bytes(blob)
        (tmp / "in.f32").write_bytes(x.astype("<f4").tobytes())
        r = subprocess.run([a.exe, str(tmp / "k.dvx"), str(tmp / "in.f32"), str(tmp / "out.f32"), "32"],
                           capture_output=True, text=True)
        print(r.stderr.strip())
        if r.returncode:
            sys.exit(r.returncode)
        y = np.frombuffer((tmp / "out.f32").read_bytes(), "<f4").reshape(-1, 2).T
    peak = np.abs(y).max()
    if peak > 1.0:
        print(f"note: peak {peak:.2f} > 1.0, scaling output by {1/peak:.2f} to avoid clipping")
        y = y / peak
    wavfile.write(a.out, G.SR, y.T.astype(np.float32))
    print(f"wrote {a.out}: {y.shape[1] / G.SR:.1f} s stereo")


if __name__ == "__main__":
    main()
