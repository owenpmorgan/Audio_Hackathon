#!/usr/bin/env python3
"""
Vocal-effects style transfer (Yu et al., WASPAA 2025) on the Pi:
reference WAV + dry WAV  ->  DiffVox settings  ->  coefficient packet (+ UART).

    python pi/match.py --ref ref.wav --dry dry.wav --out results/demo1
    python pi/match.py --ref ref.wav --dry dry.wav --out results/demo1 \\
           --steps 200 --time-limit 600 --uart /dev/ttyAMA0 --baud 921600 --send-every 25

Follows the authors' ito.py (one_evaluation): both files loudness-normalised to
-18 LUFS, split into chunks, settings start at the prior mean and are optimised
with Adam on  -log p(ref | theta, dry) - alpha * log p(theta).
No retraining: the prior is presets/internal/gaussian.npz as shipped.

Differences from ito.py, all optional:
  * MFCC / MIR fingerprints are re-implemented without torchaudio (pi/encoders.py).
    AFx-Rep (the paper's best) isn't available yet.
  * --fast-reverb (default on) renders the reverb impulse response at 4 s instead of
    12 s *during matching only*. The settings found are the same kind; the FPGA's
    recursive reverb isn't affected. Use --full-reverb for the paper's exact setup.
  * Default step size 0.03 (paper 0.01 over 1000 steps) so short Pi runs get further.
  * The best settings so far are kept, a time limit can stop the run early, and the
    current packet can be sent over UART every N steps so the sound "morphs" live.

Outputs in --out:
  frame_best.bin       the FPGA frame (diffvox_pack.py format, --sr, default 48 kHz)
  bank_best.bin        the same settings as a docs/UART_PROTOCOL.md bank
  packet_best.dvx      44.1 kHz coefficient packet for the C library (dvx_blob_t)
  settings_best.json   the same settings in Hz / dB / ms
  theta_best.npy       raw 130-dim parameter vector (re-export with tools/export_coefs.py)
  preview_best.wav     the dry file processed with the best settings (authors' model)
  ref_norm.wav, dry_norm.wav   inputs after normalisation, for A/B listening
  log.csv              per-step loss and timing
"""
import argparse, copy, csv, json, math, sys, time, zlib
from math import gcd
from pathlib import Path

import numpy as np
import torch
import yaml
from scipy.io import wavfile
from scipy.signal import resample_poly

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "golden"), str(ROOT / "pi")]
import torch_ref as T                      # noqa: E402  (also puts DiffVox on sys.path)
from hydra.utils import instantiate        # noqa: E402
import encoders                            # noqa: E402
import dvx_bank as B                       # noqa: E402
import dvx_proto as PR                     # noqa: E402
import arty_link as AL                     # noqa: E402
import dvx_golden as G                     # noqa: E402
import export_coefs as E                   # noqa: E402

SR = 44100
LUFS = -18.0

# The authors' delay raises its low-pass response to integer powers via
# torch.polar(|H|**n, angle(H)*n). The low-pass has an exact zero at Nyquist, where
# angle() has a 0/0 gradient, so delay time and its filter get NaN gradients and
# would stay frozen. Sanitising the gradient of every rfft output fixes that without
# changing any forward computation.
_rfft = torch.fft.rfft
def _rfft_safe(*args, **kw):
    out = _rfft(*args, **kw)
    if out.requires_grad:
        out.register_hook(lambda g: torch.nan_to_num(g, nan=0.0, posinf=0.0, neginf=0.0))
    return out
torch.fft.rfft = _rfft_safe


# ------------------------------------------------------------------ audio ---
def load_wav(path, mono):
    sr, x = wavfile.read(path)
    if x.dtype.kind == "i":
        x = x / float(np.iinfo(x.dtype).max)
    elif x.dtype.kind == "u":
        x = (x - 128) / 128.0
    x = np.asarray(x, dtype=np.float64)
    x = x[:, None] if x.ndim == 1 else x                     # (T, C)
    if sr != SR:
        g = gcd(sr, SR)
        x = resample_poly(x, SR // g, sr // g, axis=0)
    if mono:
        x = x.mean(1, keepdims=True)
    elif x.shape[1] == 1:
        print(f"warning: {path} is mono; references should be stereo (side-channel fingerprint will be empty)")
        x = np.repeat(x, 2, axis=1)
    else:
        x = x[:, :2]
    return x


def normalise(x, target=LUFS):
    import pyloudnorm as pyln
    meter = pyln.Meter(SR)
    lufs = meter.integrated_loudness(x)
    if not np.isfinite(lufs):
        raise SystemExit("input is silent (loudness -inf)")
    return x * 10 ** ((target - lufs) / 20), lufs


def chunks(x, n):
    """(T, C) -> (B, C, n). Short files become one chunk of their full length."""
    T_ = x.shape[0]
    if T_ <= n:
        return torch.from_numpy(x.T.copy()).float()[None]
    k = T_ // n
    return torch.from_numpy(x[: k * n].reshape(k, n, -1).transpose(0, 2, 1).copy()).float()


# ------------------------------------------------------------- objective ---
def logp_y(y, mu, std):
    """ito.py logp_y_given_x, with arccos kept away from +/-1 for finite gradients."""
    cos = torch.arccos((y @ mu).clamp(-1 + 1e-6, 1 - 1e-6))
    return -0.5 * (cos / std) ** 2 - 0.5 * math.log(2 * math.pi) - std.log()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", required=True, help="processed reference (stereo WAV, any rate)")
    ap.add_argument("--dry", required=True, help="dry/raw vocal (WAV, any rate; mixed to mono)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--encoder", default="mfcc", choices=["mfcc", "mir"])
    ap.add_argument("--alpha", type=float, default=1.0, help="prior strength (paper: best 1.0 for MFCC/MIR)")
    ap.add_argument("--steps", type=int, default=None, help="default 200 (60 with --eq-only)")
    ap.add_argument("--lr", type=float, default=None,
                    help="Adam step size; default 0.03 (paper: 0.01 over 1000 steps), 1.0 with --eq-only "
                         "(EQ gains are in dB, so big EQ moves need big steps)")
    ap.add_argument("--time-limit", type=float, default=0, help="stop after this many seconds (0 = off)")
    ap.add_argument("--chunk", type=float, default=11.0, help="chunk length in seconds (paper: 11)")
    rv = ap.add_mutually_exclusive_group()
    rv.add_argument("--fast-reverb", dest="fast_reverb", action="store_true", default=True)
    rv.add_argument("--full-reverb", dest="fast_reverb", action="store_false")
    ap.add_argument("--init-preset", type=int, help="start from DiffVox preset N instead of the prior mean")
    ap.add_argument("--threads", type=int, default=0)
    ap.add_argument("--sr", type=int, default=44100, help="sample rate of the FPGA bank (bank_*.bin)")
    ap.add_argument("--uart", help="FPGA serial port, e.g. /dev/ttyUSB1 (Arty USB-UART), or emu:// for a software FPGA")
    ap.add_argument("--protocol", default="arty", choices=["arty", "dvx"],
                    help="arty = the FPGA team's frame (diffvox_pack.py v1, ACK/NAK); dvx = docs/UART_PROTOCOL.md")
    ap.add_argument("--baud", type=int, default=921600)
    ap.add_argument("--send-every", type=int, default=0, help="send current best packet every N steps (0 = only at end)")
    ap.add_argument("--no-preview", action="store_true")
    ap.add_argument("--eq-only", action="store_true",
                    help="optimise and render only the 14 main-EQ settings (much faster; matches an EQ-only FPGA). "
                         "Other settings stay at their starting values; the side-channel fingerprint is not used")
    ap.add_argument("--max-seconds", type=float, default=0,
                    help="use only the first N seconds of each file (faster steps; 0 = whole file)")
    a = ap.parse_args()

    if a.steps is None:
        a.steps = 60 if a.eq_only else 200
    if a.lr is None:
        a.lr = 1.0 if a.eq_only else 0.03
    if a.threads:
        torch.set_num_threads(a.threads)
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)

    # ---- model, prior, initial settings (all as shipped by the authors)
    ref_pack = T.load(config="presets/fx_config.yaml")
    cfg = yaml.safe_load(open(T.DIFFVOX / "presets/fx_config.yaml"))
    if a.fast_reverb:
        cfg = copy.deepcopy(cfg)
        cfg["model"]["_args_"][7]["_args_"][1]["ir_duration"] = 4
    fx = instantiate(cfg["model"]).eval()
    to_sd = ref_pack["to_sd"]
    mean = torch.tensor(ref_pack["mean"], dtype=torch.float32)
    L = torch.linalg.cholesky(torch.tensor(ref_pack["cov"], dtype=torch.float32))
    logdet = 2 * torch.log(torch.diagonal(L)).sum()
    logp_x = lambda v: -0.5 * ((torch.cholesky_solve((v - mean)[:, None], L).squeeze(1) @ (v - mean))
                               + logdet + v.numel() * math.log(2 * math.pi))
    init = mean.clone() if a.init_preset is None else torch.tensor(ref_pack["presets"][a.init_preset], dtype=torch.float32)

    # ---- audio
    ref, ref_lufs = normalise(load_wav(a.ref, mono=False))
    dry, dry_lufs = normalise(load_wav(a.dry, mono=True))
    if a.max_seconds:
        ref, dry = ref[: int(SR * a.max_seconds)], dry[: int(SR * a.max_seconds)]
    wavfile.write(out / "ref_norm.wav", SR, ref.astype(np.float32))
    wavfile.write(out / "dry_norm.wav", SR, dry.astype(np.float32))
    n = int(SR * a.chunk)
    ref_b, dry_b = chunks(ref, n), chunks(dry, n)
    peak_scaler = 1.0 / ref_b.abs().max()
    ref_b = ref_b * peak_scaler
    print(f"ref: {ref.shape[0]/SR:.1f} s ({ref_lufs:.1f} LUFS) -> {ref_b.shape[0]} chunk(s); "
          f"dry: {dry.shape[0]/SR:.1f} s ({dry_lufs:.1f} LUFS) -> {dry_b.shape[0]} chunk(s)")
    print(f"encoder={a.encoder} alpha={a.alpha} steps={a.steps} lr={a.lr} "
          f"reverb IR={'4 s (fast)' if a.fast_reverb else '12 s (paper)'} threads={torch.get_num_threads()}")

    embed = encoders.build(a.encoder)
    EQ_IDX = torch.arange(14)                     # peq0, peq1, low/high shelf, low/high-pass (vector layout)
    if a.eq_only:
        fx_run = torch.nn.Sequential(*[fx[i] for i in range(6)])
        eq_keys = lambda sd: {k: v for k, v in sd.items() if k.split(".")[0] in {"0", "1", "2", "3", "4", "5"}}
        render = lambda th: torch.func.functional_call(fx_run, eq_keys(to_sd(th)), dry_b).expand(-1, 2, -1)
        print("EQ-only mode: optimising the 14 EQ settings; delay/reverb/compressor fixed at the start values")
    else:
        render = lambda th: torch.func.functional_call(fx, to_sd(th), dry_b)
    with torch.no_grad():
        ref_m, ref_s = embed(ref_b)

    link = arty_port = None
    if a.uart and a.protocol == "arty":
        arty_port = AL.open_port(a.uart, a.baud)
        print(f"FPGA: Arty frame v{AL.FRAME_VERSION} ({AL.TOTAL_WORDS} words) on {a.uart} @ {a.baud}")
    elif a.uart:
        link = PR.Link(PR.open_port(a.uart, a.baud))
        try:
            info = link.ping()
            print(f"FPGA: protocol v{info['version']}, {info['sample_rate']} Hz, bank {info['bank_size']} B")
            if info["sample_rate"] != a.sr:
                print(f"warning: FPGA runs at {info['sample_rate']} Hz but --sr is {a.sr}")
        except (IOError, TimeoutError) as ex:
            print(f"warning: FPGA not answering ({ex}); matching continues, banks are still saved")

    def export(theta, tag):
        th = theta.detach().double().numpy()
        p = G.decode(th)
        (out / f"packet_{tag}.dvx").write_bytes(E.pack(G.design(p)))        # 44.1 kHz, C library format
        cf = G.design(p, a.sr)
        bank = B.pack(cf)                                                   # bank v2 (docs/UART_PROTOCOL.md)
        (out / f"bank_{tag}.bin").write_bytes(bank)
        frame = AL.build_frame(AL.build_words(cf))                          # Arty frame (diffvox_pack.py v1, gain-staged PEQ)
        (out / f"frame_{tag}.bin").write_bytes(frame)
        np.save(out / f"theta_{tag}.npy", th)
        return {"bank": bank, "frame": frame, "design": cf}

    def send(pkt, why):
        if arty_port is not None:
            ok, msg = AL.send(pkt["frame"], arty_port)
            print(f"  -> frame to FPGA ({why}): {msg}")
            trim_db = AL.gain_stage_peq(pkt['design']['peq'], pkt['design']['sr'])[3]
            print(f"     EQ now: {AL.eq_readout(pkt['design'])}{f' | trim {trim_db:+.1f} dB' if trim_db < -0.05 else ''}", flush=True)
            return
        if link is None:
            return
        bank = pkt["bank"]
        t0 = time.perf_counter()
        try:
            status, crc = link.write_bank(bank)
            okc = status == 0 and crc == (zlib.crc32(bank) & 0xFFFFFFFF)
            if okc:
                link.commit()
            print(f"  -> bank to FPGA ({why}): {'CRC ok, committed' if okc else 'CRC MISMATCH, not committed'} "
                  f"({1000*(time.perf_counter()-t0):.0f} ms)")
        except (IOError, TimeoutError) as ex:
            print(f"  -> bank to FPGA ({why}) failed: {ex}")

    # ---- optimisation (ito.py one_evaluation)
    theta = torch.nn.Parameter(init.clone())
    opt = torch.optim.Adam([theta], lr=a.lr)
    best = (float("inf"), theta.detach().clone(), -1)
    t_start = time.perf_counter()
    with open(out / "log.csv", "w", newline="") as lf:
        log = csv.writer(lf); log.writerow(["step", "seconds", "loss", "loglik", "logprior", "mid_deg", "side_deg"])
        for i in range(a.steps):
            t0 = time.perf_counter()
            pred = render(theta) * peak_scaler
            m, s = embed(pred, mid_only=a.eq_only)
            mc = torch.arccos((m @ ref_m.T).clamp(-1 + 1e-6, 1 - 1e-6))
            mstd = mc.square().mean().sqrt() + 1e-6
            if s is not None:
                sc = torch.arccos((s @ ref_s.T).clamp(-1 + 1e-6, 1 - 1e-6))
                sstd = sc.square().mean().sqrt() + 1e-6
            else:
                sstd = torch.tensor(float("nan"))
            ll = logp_y(ref_m, m.T, mstd).mean()
            if not a.eq_only:
                ll = ll + logp_y(ref_s, s.T, sstd).mean()
            lp = logp_x(theta)
            loss = -ll - a.alpha * lp if a.alpha > 0 else -ll
            opt.zero_grad(); loss.backward()
            theta.grad = torch.nan_to_num(theta.grad, nan=0.0, posinf=0.0, neginf=0.0)   # belt and braces
            if a.eq_only:
                keep = torch.zeros_like(theta.grad); keep[EQ_IDX] = 1.0
                theta.grad *= keep
            if loss.item() < best[0]:
                best = (loss.item(), theta.detach().clone(), i)
            opt.step()
            dt = time.perf_counter() - t0
            el = time.perf_counter() - t_start
            log.writerow([i, f"{dt:.3f}", f"{loss.item():.5f}", f"{ll.item():.5f}", f"{lp.item():.3f}",
                          f"{math.degrees(mstd.item()):.3f}", f"{math.degrees(sstd.item()):.3f}"]); lf.flush()
            if i % 10 == 0 or i == a.steps - 1:
                print(f"step {i:4d}  {dt:5.2f} s  loss {loss.item():9.4f}  fingerprint distance mid {math.degrees(mstd.item()):5.2f}° "
                      f"side {math.degrees(sstd.item()):5.2f}°  elapsed {el/60:5.1f} min", flush=True)
            if a.send_every and (i + 1) % a.send_every == 0:
                send(export(best[1], "best"), f"best at step {best[2]}")
            if a.time_limit and el > a.time_limit:
                print(f"time limit reached after {i + 1} steps")
                break

    # ---- results
    blob = export(best[1], "best")
    export(theta, "final")
    settings = G.decode(best[1].double().numpy())
    clean = lambda o: ({k: clean(v) for k, v in o.items()} if isinstance(o, dict) else
                       [clean(v) for v in o] if isinstance(o, (list, tuple, np.ndarray)) else
                       o if isinstance(o, str) else round(float(o), 4))
    (out / "settings_best.json").write_text(json.dumps(clean(settings), indent=1))
    print(f"best loss {best[0]:.4f} at step {best[2]}; total {(time.perf_counter()-t_start)/60:.1f} min")
    print(f"delay {settings['delay']['ms']:.0f} ms, comp ratio {settings['comp']['cmp_ratio']:.1f}, "
          f"threshold {settings['comp']['cmp_th']:.1f} dB, reverb send {settings['send']:.2f}")
    send(blob, "final best")

    if not a.no_preview:
        fx_full = instantiate(yaml.safe_load(open(T.DIFFVOX / "presets/fx_config.yaml"))["model"]).eval()
        if a.eq_only:   # preview what an EQ-only FPGA plays
            fx_full = torch.nn.Sequential(*[fx_full[i] for i in range(6)])
        with torch.no_grad():
            sd = to_sd(best[1])
            if a.eq_only:
                sd = {k: v for k, v in sd.items() if k.split(".")[0] in {"0", "1", "2", "3", "4", "5"}}
            y = torch.func.functional_call(fx_full, sd, torch.from_numpy(dry.T.copy()).float()[None])[0]
            if y.shape[0] == 1:
                y = y.expand(2, -1)
        y = y.numpy().T
        pk = np.abs(y).max()
        if pk > 1:
            y = y / pk
        wavfile.write(out / "preview_best.wav", SR, y.astype(np.float32))
        print("preview ->", out / "preview_best.wav")
    print("frame   ->", out / "frame_best.bin", f"({a.sr} Hz, Arty frame v{AL.FRAME_VERSION})")
    print("bank    ->", out / "bank_best.bin", f"({a.sr} Hz, protocol-v1 bank)")
    print("packet  ->", out / "packet_best.dvx", "(44.1 kHz, C library)")


if __name__ == "__main__":
    main()
