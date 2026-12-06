"""
Style fingerprints ("encoders") from the paper, implemented in plain torch so
torchaudio isn't needed on the Pi.

    mir  : RMS, crest, spread, spectral centroid/bandwidth/flatness -> mean/std/skew/kurt
           (identical module graph to st_ito.utils.load_mir_feature_extractor)
    mfcc : 25 MFCCs from 128 HTK mel bands, 2048/1024, -> mean/std/skew/kurt
           (re-implementation of torchaudio.transforms.MFCC defaults used by the paper)

Both take stereo audio (B, 2, T), convert to mid/side and return two
L2-normalised embeddings (mid, side), as st_ito.utils.get_feature_embeds does.
"""
import math
import torch
from modules.encoder import (StatisticReduction, LogCrest, LogRMS, LogSpread, LogSpectralBandwidth,
                             LogSpectralCentroid, LogSpectralFlatness, Frame, MapAndMerge)
from modules.fx import hadamard

SR = 44100


class Spec(torch.nn.Module):
    """torchaudio.transforms.Spectrogram(n_fft, hop, center=False, power=p) equivalent."""
    def __init__(self, n_fft=2048, hop=1024, power=1.0):
        super().__init__()
        self.n_fft, self.hop, self.power = n_fft, hop, power
        self.register_buffer("win", torch.hann_window(n_fft), persistent=False)

    def forward(self, x):
        sh = x.shape
        S = torch.stft(x.reshape(-1, sh[-1]), self.n_fft, self.hop, window=self.win,
                       center=False, return_complex=True).abs()
        if self.power != 1.0:
            S = S.pow(self.power)
        return S.reshape(*sh[:-1], *S.shape[-2:])


def _mel_fbanks(n_freqs, f_min, f_max, n_mels, sr):
    """torchaudio.functional.melscale_fbanks(norm=None, mel_scale='htk')."""
    hz2mel = lambda f: 2595.0 * math.log10(1.0 + f / 700.0)
    all_freqs = torch.linspace(0, sr // 2, n_freqs)
    m_pts = torch.linspace(hz2mel(f_min), hz2mel(f_max), n_mels + 2)
    f_pts = 700.0 * (10 ** (m_pts / 2595.0) - 1.0)
    f_diff = f_pts[1:] - f_pts[:-1]
    slopes = f_pts.unsqueeze(0) - all_freqs.unsqueeze(1)
    down = -slopes[:, :-2] / f_diff[:-1]
    up = slopes[:, 2:] / f_diff[1:]
    return torch.clamp(torch.min(down, up), min=0.0)          # (n_freqs, n_mels)


def _dct(n_mfcc, n_mels):
    """torchaudio.functional.create_dct(norm='ortho')."""
    n = torch.arange(n_mels, dtype=torch.float32)
    k = torch.arange(n_mfcc, dtype=torch.float32).unsqueeze(1)
    dct = torch.cos(math.pi / n_mels * (n + 0.5) * k)
    dct[0] *= 1.0 / math.sqrt(2.0)
    dct *= math.sqrt(2.0 / n_mels)
    return dct.t()                                             # (n_mels, n_mfcc)


class MFCC(torch.nn.Module):
    def __init__(self, sr=SR, n_mfcc=25, n_fft=2048, hop=1024, n_mels=128, top_db=80.0):
        super().__init__()
        self.spec = Spec(n_fft, hop, power=2.0)
        self.register_buffer("fb", _mel_fbanks(n_fft // 2 + 1, 0.0, sr / 2, n_mels, sr), persistent=False)
        self.register_buffer("dct", _dct(n_mfcc, n_mels), persistent=False)
        self.top_db = top_db

    def forward(self, x):                                      # x: (B, C, T)
        S = self.spec(x)                                       # (B, C, F, frames)
        mel = (S.transpose(-1, -2) @ self.fb).transpose(-1, -2)
        db = 10.0 * torch.log10(mel.clamp(min=1e-10))
        # top_db clamp per batch item over (channel, mel, time), as torchaudio does
        peak = db.amax(dim=(-3, -2, -1), keepdim=True)
        db = torch.maximum(db, peak - self.top_db)
        return (db.transpose(-1, -2) @ self.dct).transpose(-1, -2)   # (B, C, n_mfcc, frames)


def build(name: str):
    if name == "mir":
        net = torch.nn.Sequential(
            MapAndMerge([
                torch.nn.Sequential(Frame(2048, 1024), MapAndMerge([LogRMS(), LogCrest(), LogSpread()], dim=-2)),
                torch.nn.Sequential(Spec(2048, 1024, 1.0),
                                    MapAndMerge([LogSpectralCentroid(), LogSpectralBandwidth(), LogSpectralFlatness()], dim=-2)),
            ], dim=-2),
            StatisticReduction(), torch.nn.Flatten(-2, -1))
    elif name == "mfcc":
        net = torch.nn.Sequential(MFCC(), StatisticReduction(), torch.nn.Flatten(-2, -1))
    else:
        raise ValueError(f"unknown encoder {name!r} (mir | mfcc)")

    def embed(y, mid_only=False):                              # y: (B, 2, T) stereo
        h = hadamard(y)
        if mid_only:   # mono material: the side channel is silent, and its statistics would be NaN
            return torch.nn.functional.normalize(net(h[:, :1]), p=2, dim=-1)[:, 0], None
        e = torch.nn.functional.normalize(net(h), p=2, dim=-1)
        return e[:, 0], e[:, 1]                                # mid, side
    return embed
