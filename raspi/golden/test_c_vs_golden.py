"""C library vs numpy golden model (causal 'rt' mode, same latency => no alignment)."""
import subprocess, sys, tempfile
from pathlib import Path
import numpy as np
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "golden"), str(ROOT / "tools")]
import dvx_golden as G
import export_coefs as E
from testsig import test_signal

PDIR = E.DIFFVOX / "presets" / "internal"


def presets():
    raw = np.load(PDIR / "raw_params.npy")[:, np.load(PDIR / "feature_mask.npy")][np.load(PDIR / "train_index.npy")]
    return [("prior mean", np.load(PDIR / "gaussian.npz")["mean"])] + [(f"preset #{i}", raw[i]) for i in (0, 37, 101, 200, 333, 7)]


def snr(ref, y):
    return 20 * np.log10(np.sqrt(np.mean(ref ** 2)) / (np.sqrt(np.mean((ref - y) ** 2)) + 1e-30))


def main():
    x = test_signal(4.0, seed=1)
    tmp = Path(tempfile.mkdtemp())
    (tmp / "in.f32").write_bytes(x.astype("<f4").tobytes())
    ok = True
    for name, theta in presets():
        c = G.design(G.decode(theta))
        (tmp / "k.dvx").write_bytes(E.pack(c))
        yg = G.render(x, c, "rt")
        row = f"{name:12s} delay {c['delay']['n']/44.1:6.1f} ms |"
        for exe, label, floor in (("dvx_render_ref", "f32/1s", 60.0), ("dvx_render", "on-chip cfg", None)):
            r = subprocess.run([str(ROOT / "build" / exe), str(tmp / "k.dvx"), str(tmp / "in.f32"), str(tmp / "out.f32"), "32"],
                               capture_output=True, text=True)
            if r.returncode:
                print(r.stderr); sys.exit(1)
            yc = np.frombuffer((tmp / "out.f32").read_bytes(), "<f4").reshape(-1, 2).T
            v = snr(yg, yc)
            clamped = "clamped" in r.stderr
            row += f" {label}: {v:6.1f} dB{' (delay clamped)' if clamped else ''} |"
            if floor and v < floor:
                ok = False
        print(row)
    print(r.stderr.strip())
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
