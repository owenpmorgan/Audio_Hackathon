"""Validate the numpy golden model against SonyResearch/diffvox (torch, rt_config)."""
import sys, math
from pathlib import Path
import numpy as np, torch
ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "golden")]
import torch_ref as T
import dvx_golden as G
from testsig import test_signal


def main():
    ref = T.load()
    x = test_signal()
    cases = [("prior mean", ref["mean"])] + [
        (f"preset #{i}", ref["presets"][i]) for i in (0, 37, 101, 200, 333)]
    worst = 0
    for name, theta in cases:
        fx = T.set_params(ref, theta)
        with torch.no_grad():
            yt = fx(torch.from_numpy(x)[None, None]).squeeze(0).numpy()
        p = G.decode(theta)
        # spot-check decoded params against the module's parametrised values
        m = fx[6].params
        assert abs(float(m.cmp_ratio) - p["comp"]["cmp_ratio"]) < 1e-4
        assert abs(float(fx[0].params.freq) - p["peq0"]["freq"]) < 1e-2
        U_t = fx[7].effects[1].params.U.detach().numpy()
        assert np.allclose(U_t, p["fdn"]["U"], atol=1e-5)
        yg = G.process(x, theta, "exact")
        err = np.max(np.abs(yg - yt)); rms = np.sqrt(np.mean(yt ** 2))
        snr = 20 * np.log10(rms / (np.sqrt(np.mean((yg - yt) ** 2)) + 1e-20))
        # causal (firmware) version, aligned by its latency
        N = math.ceil(p["comp"]["lookahead_ms"] * 1e-3 * G.SR)
        yr = G.process(x, theta, "rt")[:, N:]
        snr_rt = 20 * np.log10(rms / (np.sqrt(np.mean((yr - yt[:, :yr.shape[1]]) ** 2)) + 1e-20))
        print(f"{name:12s} delay={p['delay']['ms']:6.1f}ms la={p['comp']['lookahead_ms']:5.2f}ms "
              f"max|err|={err:.2e}  SNR exact={snr:6.1f} dB  SNR rt={snr_rt:6.1f} dB")
        worst = max(worst, err)
    print("worst max abs err (exact):", worst)


if __name__ == "__main__":
    main()
