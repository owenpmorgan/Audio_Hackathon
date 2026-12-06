"""Usage: python ito_step_bench.py [fx_config] [clip_seconds] [steps]
Time one ITO step (render 11 s through the differentiable DiffVox chain,
MIR embedding of mid/side, Gaussian-prior MAP loss, backward, Adam) on CPU."""
import sys, time, math
from pathlib import Path
import numpy as np, torch
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import torch_ref as T
from modules.encoder import (StatisticReduction, LogCrest, LogRMS, LogSpread, LogSpectralBandwidth,
                             LogSpectralCentroid, LogSpectralFlatness, Frame, MapAndMerge)
from modules.fx import hadamard

class Spec(torch.nn.Module):   # torchaudio.Spectrogram(n_fft=2048, hop=1024, center=False, power=1)
    def forward(self, x):
        sh = x.shape
        S = torch.stft(x.reshape(-1, sh[-1]), 2048, 1024, window=torch.hann_window(2048), center=False, return_complex=True).abs()
        return S.reshape(*sh[:-1], *S.shape[-2:])

mir = torch.nn.Sequential(MapAndMerge([
        torch.nn.Sequential(Frame(2048, 1024), MapAndMerge([LogRMS(), LogCrest(), LogSpread()], dim=-2)),
        torch.nn.Sequential(Spec(), MapAndMerge([LogSpectralCentroid(), LogSpectralBandwidth(), LogSpectralFlatness()], dim=-2)),
      ], dim=-2), StatisticReduction(), torch.nn.Flatten(-2, -1))
emb = lambda y: torch.nn.functional.normalize(mir(hadamard(y)), dim=-1).unbind(1)

def logp_y(y, mu, std):
    return -0.5 * (torch.arccos((y @ mu).clamp(-1 + 1e-6, 1 - 1e-6)) / std) ** 2 - std.log()

ref = T.load(config=sys.argv[1] if len(sys.argv) > 1 else "presets/fx_config.yaml")
fx = ref["fx"].eval()
mean = torch.tensor(ref["mean"], dtype=torch.float32); cov = torch.tensor(ref["cov"], dtype=torch.float32)
L = torch.linalg.cholesky(cov)
logp_x = lambda v: -0.5 * torch.cholesky_solve((v - mean)[:, None], L).squeeze(1) @ (v - mean)
torch.manual_seed(0)
n = int(44100 * float(sys.argv[2] if len(sys.argv) > 2 else 11))
raw = torch.randn(1, 1, n) * 0.1
with torch.no_grad():
    T.set_params(ref, ref["presets"][5]); refm, refs = emb(fx(raw.roll(3000, -1)))
theta = torch.nn.Parameter(mean.clone()); opt = torch.optim.Adam([theta], lr=0.01)
times = []
NSTEPS = int(sys.argv[3]) if len(sys.argv) > 3 else 6
for i in range(NSTEPS):
    t0 = time.perf_counter()
    y = torch.func.functional_call(fx, ref["to_sd"](theta), raw)
    m, s = emb(y)
    cm = torch.arccos((m @ refm.T).clamp(-1 + 1e-6, 1 - 1e-6)); cs = torch.arccos((s @ refs.T).clamp(-1 + 1e-6, 1 - 1e-6))
    ll = logp_y(refm, m.T, cm.square().mean().sqrt() + 1e-6).mean() + logp_y(refs, s.T, cs.square().mean().sqrt() + 1e-6).mean()
    loss = -ll - 0.1 * logp_x(theta)
    opt.zero_grad(); loss.backward()
    # The authors' eval-mode delay yields NaN gradients for delay time and its
    # low-pass (vector indices 24, 27, 28); zero them so Adam stays finite.
    theta.grad = torch.nan_to_num(theta.grad, nan=0.0, posinf=0.0, neginf=0.0)
    print(f"step {i}: {time.perf_counter() - t0:.2f} s  loss={loss.item():.3f}", flush=True)
    opt.step()
    times.append(time.perf_counter() - t0)
print(f"threads={torch.get_num_threads()} clip={n/44100:.1f}s step times: " + " ".join(f"{t:.2f}" for t in times))
st = np.median(times[1:])
print(f"median {st:.2f} s/step -> 1000 steps = {st*1000/60:.1f} min, 200 steps = {st*200/60:.1f} min")
print("theta finite:", bool(torch.isfinite(theta).all()))
