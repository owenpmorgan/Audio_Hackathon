"""Fingerprint distance from a reference to other files (same encoder/normalisation as match.py).
Usage: python3 pi/fingerprint_dist.py REF.wav FILE.wav [FILE.wav ...] [--encoder mfcc|mir]"""
import sys, math, torch
from pathlib import Path
sys.path[:0] = [str(Path(__file__).resolve().parent)]
from match import load_wav, normalise
import encoders
args = [a for a in sys.argv[1:] if not a.startswith("--")]
enc = "mir" if "--encoder" in sys.argv and sys.argv[sys.argv.index("--encoder") + 1] == "mir" else "mfcc"
if enc == "mir": args.remove("mir")
emb = encoders.build(enc)
def E(p):
    x, _ = normalise(load_wav(p, mono=False))
    t = torch.from_numpy(x.T.copy()).float()[None]; t = t / t.abs().max()
    with torch.no_grad(): m, s = emb(t)
    return m[0], s[0]
rm, rs = E(args[0])
deg = lambda a, b: math.degrees(math.acos(max(-1.0, min(1.0, float(a @ b)))))
print(f"encoder={enc}, distances from {args[0]}:")
for f in args[1:]:
    m, s = E(f)
    print(f"  {f:45s} mid {deg(m, rm):6.2f}°   side {deg(s, rs):6.2f}°")
