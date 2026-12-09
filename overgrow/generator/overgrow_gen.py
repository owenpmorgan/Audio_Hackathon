#!/usr/bin/env python3
"""
Overgrow's local sound generator.

Keeps a "pantry" of fresh nature sounds made on this machine with Stable Audio
Open Small (stabilityai/stable-audio-open-small), so the plugin never has to
repeat itself: it takes a fresh sound, uses it a few times, and takes another.
Generation only runs while a plugin instance is being played, and the daemon
quits by itself after a few idle minutes. Sounds left in the pantry survive,
so the next session starts with fresh material straight away.

Everything goes through files under --root (default
~/Library/Application Support/Overgrow/Generator):

  demand/<instance>.json  written by each plugin instance every few seconds while
                          it is being played:
                            {"updated": unix_time, "active": true,
                             "want": {"oneshots": 24, "beds": 6, "calls": 16},
                             "key": "B", "minor": true}
  pantry/oneshots/*.wav   fresh sounds, 44.1 kHz 16-bit stereo, each with a .json
  pantry/beds/*.wav       next to it ({"name", "prompt", "seed", "pitchHz", "kind", ...}).
  pantry/calls/*.wav      Written atomically. A plugin claims a sound by renaming it
                          away, then deletes it once loaded.
                            oneshots: short hits the plugin fires on your picking
                            beds:     long textures (water, air, rain, life), two play at once
                            calls:    wildlife (birdsong, frogs, owls) calling on its own
  status.json             this daemon's state for the plugin's UI
  daemon.lock             one daemon per user
  daemon.log              output when launched by the plugin

Usage:
  overgrow_gen.py                      run as the pantry daemon (the plugin starts it)
  overgrow_gen.py --warmup             load the model, make one batch, print timings
  overgrow_gen.py --make DIR --oneshots 12 --beds 6 --calls 8   fill DIR/{oneshots,beds,calls} once
  --backend fake                       synthetic placeholder sounds (tests, no model)
"""

import argparse
import fcntl
import glob
import json
import math
import os
import random
import re
import signal
import sys
import time
import traceback
import wave
from pathlib import Path

import numpy as np

DEFAULT_ROOT = Path.home() / "Library" / "Application Support" / "Overgrow" / "Generator"
MODEL_ID = "stabilityai/stable-audio-open-small"
POOLS = ("oneshots", "beds", "calls")

DEMAND_MAX_AGE = 20.0                                   # a plugin that has not written for this long is not playing
DEFAULT_WANT = {"oneshots": 24, "beds": 6, "calls": 16}  # pantry stock to keep ready
MAX_STOCK = {"oneshots": 64, "beds": 12, "calls": 40}    # hard cap on disk
BATCH = {"oneshots": 4, "beds": 2, "calls": 4}
SECONDS = {"oneshots": (1.5, 3.0), "beds": (10.0, 11.0), "calls": (3.0, 5.0)}
OUTPUT_RATE = 44100

# ---------------------------------------------------------------------------------------------
# What to ask for. One-shots come in families (one material per batch) so the plugin's palette,
# which takes the newest sounds together, stays coherent; beds follow the mood of your key.

ONESHOT_FAMILIES = {
    "water": [
        "a single water droplet falling into a still pool",
        "a small water drop plinking into a metal bowl",
        "a raindrop hitting a large leaf",
        "a pebble dropped into a shallow stream",
        "a single bubble rising and popping underwater",
        "a drip echoing in a small cave",
    ],
    "wood": [
        "a soft knock on a hollow wooden box",
        "two small wooden sticks clicking together",
        "a single tap on a bamboo tube",
        "a wooden bead dropped on a table",
        "a gentle knock on an old tree trunk",
        "a wooden spoon tapping a bowl",
    ],
    "glass": [
        "a glass marble tapping on stone",
        "a soft tap on the rim of a wine glass",
        "an ice cube clinking in a glass",
        "a small glass bead dropping on ceramic",
        "a fingernail tap on a glass jar",
    ],
    "forest floor": [
        "dry autumn leaves crunching once",
        "a single rustle of a leafy branch",
        "a pine cone dropping on moss",
        "a dry twig snapping",
        "seeds rattling in a dry pod",
        "a footstep on soft forest ground",
        "a bird wing flutter",
    ],
    "stone": [
        "two river stones clicking together",
        "a small stone tapping on slate",
        "a pebble rolling briefly on wood",
        "a sea shell tapping on a rock",
        "gravel crunching under one step",
    ],
    "clay": [
        "a soft tap on a clay flower pot",
        "a ceramic bowl tapped with a fingertip",
        "a muted tap on a terracotta tile",
        "a small clay whistle chirp",
    ],
    "chimes": [
        "a single soft bamboo wind chime tone",
        "a tiny brass bell ringing once",
        "a singing bowl lightly tapped",
        "a single kalimba tine plucked softly",
        "a small wooden chime struck once",
    ],
    "ice": [
        "a thin sheet of ice cracking",
        "an icicle snapping off",
        "an ice cube dropped on stone",
        "ice crystals tinkling",
        "a frozen puddle cracking underfoot",
    ],
    "shells and seeds": [
        "two sea shells clinking together",
        "an acorn dropping on a wooden floor",
        "a walnut shell cracking",
        "a dried seed pod shaken once",
        "a hazelnut rolling on a plate",
        "a coconut shell knock",
    ],
}
ONESHOT_ADJECTIVES = ["soft", "gentle", "delicate", "tiny", "muffled", "crisp", "warm", "airy", "close"]
ONESHOT_STYLE = ["close-up foley", "isolated sound effect", "field recording", "close mic foley", "high quality foley"]

# Beds are textures only: what is continuous (water, air, rain, a chorus of insects). Anything that
# sings on its own (a bird, an owl) is a call, so it is never looped and is tuned to your key.
# (scene, kind, mood)
BED_SCENES = [
    ("a forest stream trickling over smooth rocks", "water", "neutral"),
    ("a calm river flowing", "water", "neutral"),
    ("gentle waves lapping on a pebble beach", "water", "bright"),
    ("a quiet lake shore with lapping water", "water", "neutral"),
    ("water dripping in a quiet cave", "water", "dark"),
    ("a small waterfall in a mossy ravine", "water", "neutral"),
    ("a babbling brook in a sunny meadow", "water", "bright"),
    ("underwater ambience with gentle bubbles", "water", "dark"),
    ("soft wind through pine trees", "air", "neutral"),
    ("a bamboo grove rustling in a light breeze", "air", "bright"),
    ("wind through tall dry grass", "air", "dark"),
    ("leaves rustling in a warm summer breeze", "air", "bright"),
    ("a gentle wind over an open moor", "air", "dark"),
    ("reeds swaying and rustling by a lake", "air", "neutral"),
    ("steady light rain in a forest", "rain", "neutral"),
    ("soft rain on a tent roof", "rain", "dark"),
    ("light rain falling on leaves", "rain", "dark"),
    ("a warm summer drizzle on a garden", "rain", "bright"),
    ("gentle rain on a window with distant thunder", "rain", "dark"),
    ("night crickets in a field", "life", "dark"),
    ("a chorus of frogs by a pond at night", "life", "dark"),
    ("bees humming around flowers in a garden", "life", "bright"),
    ("cicadas buzzing on a hot afternoon", "life", "bright"),
]
BED_KINDS = ("water", "air", "rain", "life")
BED_KIND_WEIGHT = {"water": 1.0, "air": 1.0, "rain": 0.8, "life": 0.5}
BED_STYLE = "calm ambient field recording, stereo, continuous steady texture, no music, no voices"

# Calls: wildlife heard here and there, each a single call or a short phrase.
CALL_FAMILIES = {
    "songbirds": [
        "a robin singing a short phrase",
        "a blackbird singing",
        "a wren singing",
        "a song thrush singing",
        "a goldfinch twittering",
        "a chickadee calling",
        "a warbler singing",
        "a skylark singing",
        "a cardinal whistling",
        "a nightingale singing a short phrase",
        "a finch chirping",
        "a sparrow chirping",
    ],
    "doves and cuckoos": [
        "a wood pigeon cooing",
        "a mourning dove cooing",
        "a cuckoo calling",
        "a collared dove calling",
    ],
    "night": [
        "a tawny owl hooting",
        "a small owl calling",
        "a single tree frog croaking",
        "a bullfrog croaking once",
        "a cricket chirping",
        "a nightjar churring",
    ],
    "water birds": [
        "a duck quacking softly",
        "a distant loon call",
        "a heron call",
        "a seagull crying in the distance",
        "a moorhen calling",
    ],
    "woodland": [
        "a woodpecker drumming on a tree",
        "a jay calling",
        "a crow cawing in the distance",
        "a pheasant calling",
        "a squirrel chattering",
    ],
}
CALL_FAMILY_WEIGHT = {"songbirds": 3.0, "doves and cuckoos": 1.0, "night": 1.0, "water birds": 0.7, "woodland": 0.8}
CALL_STYLE = ["nature field recording", "wildlife recording", "clear field recording", "natural sound"]


# What this process asked for lately, so consecutive batches differ (subjects and seeds both vary).
RECENT = {"families": [], "subjects": [], "scenes": [], "kinds": [], "calls": [], "call_families": []}


def _remember(kind, items, keep):
    RECENT[kind] = (RECENT[kind] + list(items))[-keep:]


def oneshot_prompts(rng, count):
    families = [f for f in ONESHOT_FAMILIES if f not in RECENT["families"]] or list(ONESHOT_FAMILIES)
    family = rng.choice(families)
    _remember("families", [family], keep=3)
    fresh = [s for s in ONESHOT_FAMILIES[family] if s not in RECENT["subjects"]]
    pool = fresh if len(fresh) >= count else ONESHOT_FAMILIES[family]
    picks = rng.sample(pool, k=min(count, len(pool)))
    while len(picks) < count:
        picks.append(rng.choice(ONESHOT_FAMILIES[family]))
    _remember("subjects", picks, keep=40)
    out = []
    for subject in picks:
        name = subject.removeprefix("a ").removeprefix("an ")
        prompt = f"{rng.choice(ONESHOT_ADJECTIVES)} {name}, {rng.choice(ONESHOT_STYLE)}, single isolated sound, silence after, no music"
        out.append((name, prompt, rng.uniform(*SECONDS["oneshots"]), {"family": family}))
    return out


def bed_prompts(rng, count, minor):
    """Textures of the kinds heard least lately (so the two layers can pair water with air, rain with
    life...), leaning bright in a major key and dark in a minor one."""
    if minor is None:
        mood_weight = {"bright": 1.0, "dark": 1.0, "neutral": 1.5}
    elif minor:
        mood_weight = {"bright": 0.4, "dark": 2.5, "neutral": 1.2}
    else:
        mood_weight = {"bright": 2.5, "dark": 0.4, "neutral": 1.2}
    out, used = [], set(RECENT["scenes"])
    kinds_recent = list(RECENT["kinds"])
    while len(out) < count:
        score = {k: BED_KIND_WEIGHT[k] / (1.0 + kinds_recent.count(k)) for k in BED_KINDS}
        kind = rng.choices(list(score), weights=list(score.values()))[0]
        options = [sc for sc in BED_SCENES if sc[1] == kind and sc[0] not in used] or [sc for sc in BED_SCENES if sc[1] == kind]
        scene, kind, mood = rng.choices(options, weights=[mood_weight[o[2]] for o in options])[0]
        used.add(scene)
        kinds_recent.append(kind)
        out.append((scene, f"{scene}, {BED_STYLE}", rng.uniform(*SECONDS["beds"]), {"kind": kind}))
    _remember("scenes", [sc for sc, _, _, _ in out], keep=12)
    _remember("kinds", [m["kind"] for _, _, _, m in out], keep=6)
    return out


def call_prompts(rng, count):
    """One family per batch (a dawn chorus of songbirds, or night callers), species not heard lately."""
    families = [f for f in CALL_FAMILIES if f not in RECENT["call_families"][-1:]] or list(CALL_FAMILIES)
    family = rng.choices(families, weights=[CALL_FAMILY_WEIGHT[f] for f in families])[0]
    _remember("call_families", [family], keep=2)
    fresh = [c for c in CALL_FAMILIES[family] if c not in RECENT["calls"]]
    pool = fresh if len(fresh) >= count else CALL_FAMILIES[family]
    picks = rng.sample(pool, k=min(count, len(pool)))
    while len(picks) < count:
        picks.append(rng.choice(CALL_FAMILIES[family]))
    _remember("calls", picks, keep=20)
    out = []
    for subject in picks:
        name = subject.removeprefix("a ").removeprefix("an ")
        prompt = f"{subject}, {rng.choice(CALL_STYLE)}, quiet background, no music"
        out.append((name, prompt, rng.uniform(*SECONDS["calls"]), {"family": family}))
    return out


# ---------------------------------------------------------------------------------------------
# Backends: prompt + length -> stereo float audio

class StableAudioBackend:
    name = "stable-audio-open-small"

    def __init__(self, log):
        self.log = log
        _prefer_offline_if_cached()
        os.environ.setdefault("PYTORCH_ENABLE_MPS_FALLBACK", "1")
        import torch
        from stable_audio_tools import get_pretrained_model

        self.torch = torch
        self.device = "mps" if torch.backends.mps.is_available() else "cpu"
        torch.set_num_threads(max(1, (os.cpu_count() or 4) // 2))
        t0 = time.time()
        model, config = get_pretrained_model(MODEL_ID)
        self.model = model.to(self.device).eval()
        self.sample_rate = int(config["sample_rate"])
        self.max_frames = int(config["sample_size"])
        self.log(f"model loaded on {self.device} in {time.time() - t0:.1f}s "
                 f"({self.sample_rate} Hz, up to {self.max_frames / self.sample_rate:.1f}s)")

    def generate(self, prompts, seconds, seed):
        from stable_audio_tools.inference.generation import generate_diffusion_cond

        # The latent length sets the cost: ask for just enough (multiple of the autoencoder's 2048).
        longest = max(seconds) + 0.5
        frames = int(math.ceil(longest * self.sample_rate / 2048.0)) * 2048
        frames = max(2048 * 32, min(self.max_frames, frames))
        conditioning = [{"prompt": p, "seconds_total": float(s)} for p, s in zip(prompts, seconds)]
        with self.torch.inference_mode():
            out = generate_diffusion_cond(
                self.model,
                steps=8,
                cfg_scale=1.0,  # adversarially post-trained (ARC): no classifier-free guidance
                conditioning=conditioning,
                batch_size=len(prompts),
                sample_size=frames,
                sampler_type="pingpong",
                device=self.device,
                seed=seed,
            )
        audio = out.to(self.torch.float32).cpu().numpy()
        return [audio[i] for i in range(audio.shape[0])], self.sample_rate


class FakeBackend:
    """Synthetic stand-ins (pings, drips, filtered noise) for tests without the model."""

    name = "fake"
    device = "cpu"

    def __init__(self, log):
        self.sample_rate = OUTPUT_RATE

    def generate(self, prompts, seconds, seed):
        rng = np.random.default_rng(seed)
        out = []
        for prompt, s in zip(prompts, seconds):
            n = int(s * self.sample_rate)
            t = np.arange(n) / self.sample_rate
            if s < 5:
                f = rng.uniform(300, 2500)
                env = np.exp(-t / rng.uniform(0.05, 0.4))
                tone = np.sin(2 * np.pi * f * t * (1 + 0.3 * np.exp(-t / 0.02)))
                x = env * (0.6 * tone + 0.1 * rng.standard_normal(n) * np.exp(-t / 0.01))
                x = np.stack([x, x * rng.uniform(0.7, 1.0)])
            else:
                noise = rng.standard_normal((2, n))
                k = int(self.sample_rate / rng.uniform(800, 3000))
                kernel = np.ones(k) / k
                x = np.stack([np.convolve(c, kernel, mode="same") for c in noise])
                x *= (0.7 + 0.3 * np.sin(2 * np.pi * rng.uniform(0.05, 0.3) * t))[None, :]
            out.append((0.5 * x / (np.abs(x).max() + 1e-9)).astype(np.float32))
            time.sleep(0.05)
        return out, self.sample_rate


def _prefer_offline_if_cached():
    """Skip network checks when the model and its text encoder are already downloaded."""
    hub = Path(os.environ.get("HF_HUB_CACHE", Path.home() / ".cache" / "huggingface" / "hub"))
    have_model = glob.glob(str(hub / "models--stabilityai--stable-audio-open-small" / "snapshots" / "*" / "model.safetensors"))
    have_t5 = glob.glob(str(hub / "models--t5-base" / "snapshots" / "*")) or glob.glob(str(hub / "models--google-t5--t5-base" / "snapshots" / "*"))
    if have_model and have_t5:
        os.environ.setdefault("HF_HUB_OFFLINE", "1")


# ---------------------------------------------------------------------------------------------
# Clean-up and checks on what the model made

def _resample(x, sr_in, sr_out):
    if sr_in == sr_out:
        return x
    n_out = int(round(x.shape[1] * sr_out / sr_in))
    pos = np.linspace(0, x.shape[1] - 1, n_out)
    return np.stack([np.interp(pos, np.arange(x.shape[1]), c) for c in x]).astype(np.float32)


def _frame_rms(mono, frame):
    n = len(mono) // frame
    if n == 0:
        return np.zeros(1)
    return np.sqrt((mono[: n * frame].reshape(n, frame) ** 2).mean(axis=1) + 1e-20)


REJECT_REASON = [""]


def _reject(reason):
    REJECT_REASON[0] = reason
    return None


def _single_hit(x):
    """Starts a hit right at its attack (it fires on your pick) and ends it before a second, separate hit.
    Returns (audio, whether it was cut before a second hit), or (None, False)."""
    fine = int(0.002 * OUTPUT_RATE)
    env = _frame_rms(x.mean(axis=0), fine)
    if len(env) < 10:
        return _reject("too short"), False
    attack = int(np.argmax(env > 0.25 * env.max()))  # first moment within 12 dB of the loudest
    x = x[:, max(0, attack * fine - int(0.003 * OUTPUT_RATE)):].copy()

    # A second hit: 150 ms or more in, the level jumps 8 dB above the dip just before it, to at least half the peak.
    hop = int(0.01 * OUTPUT_RATE)
    env = _frame_rms(x.mean(axis=0), hop)
    cut = False
    for j in range(15, len(env)):
        dip = j - 5 + int(np.argmin(env[j - 5 : j]))
        if env[j] >= 0.5 * env.max() and env[j] >= 2.5 * env[dip]:
            x = x[:, : dip * hop]
            fade = min(int(0.04 * OUTPUT_RATE), x.shape[1] // 4)
            x[:, -fade:] *= np.linspace(1.0, 0.0, fade, dtype=np.float32)[None, :]
            cut = True
            break
    fade_in = int(0.001 * OUTPUT_RATE)
    x[:, :fade_in] *= np.linspace(0.0, 1.0, fade_in, dtype=np.float32)[None, :]
    return x, cut


def _tame_peaks(x, limit=4.0):
    """Turns down what pokes out of a bed (a splash, a close bird): 3:1 above `limit` x its median level."""
    from numpy.lib.stride_tricks import sliding_window_view

    frame = int(0.02 * OUTPUT_RATE)
    rms = _frame_rms(x.mean(axis=0), frame)
    gain = np.maximum(rms / (limit * float(np.median(rms))), 1.0) ** (-2.0 / 3.0)
    gain = sliding_window_view(np.pad(gain, 3, mode="edge"), 7).min(axis=1)             # cover +-60 ms around a peak
    gain = np.convolve(np.pad(gain, 3, mode="edge"), np.ones(7) / 7.0, mode="valid")  # smooth the moves
    centres = (np.arange(len(gain)) + 0.5) * frame
    return (x * np.interp(np.arange(x.shape[1]), centres, gain)[None, :]).astype(np.float32)


def _spectrogram(mono, n=2048, hop=512):
    if len(mono) < n:
        mono = np.pad(mono, (0, n - len(mono)))
    frames = np.lib.stride_tricks.sliding_window_view(mono, n)[::hop]
    spec = np.abs(np.fft.rfft(frames * np.hanning(n), axis=1)) ** 2
    return spec, np.fft.rfftfreq(n, 1.0 / OUTPUT_RATE)


def chirpiness(x):
    """Share of the time something sings in a texture: a narrow tone 22 dB above the 1.5-9 kHz band,
    loud enough to hear. Measured: rain, streams, wind, waves 0.00-0.13; beds with birds 0.21-0.86."""
    spec, f = _spectrogram(x.mean(axis=0))
    band = spec[:, (f > 1500) & (f < 9000)]
    total = spec[:, f > 100].sum(axis=1) + 1e-20
    k = band.argmax(axis=1)
    i = np.arange(len(k))
    peak = band[i, k] + band[i, np.clip(k - 1, 0, band.shape[1] - 1)] + band[i, np.clip(k + 1, 0, band.shape[1] - 1)]
    tonal = peak / (3.0 * np.median(band, axis=1) + 1e-20) > 150.0
    audible = peak > 0.003 * total
    return float((tonal & audible).mean())


def _gate_background(x, floor, top):
    """Pushes the background between a call's notes down (2:1 below a threshold), so a bird placed
    in the mix does not bring its own wind and hiss along."""
    frame = int(0.01 * OUTPUT_RATE)
    rms = _frame_rms(x.mean(axis=0), frame)
    threshold = max(3.0 * floor, 0.05 * top)
    gain = np.clip(rms / threshold, 0.0, 1.0)
    gain = np.convolve(np.pad(gain, 4, mode="edge"), np.ones(9) / 9.0, mode="valid")  # ~90 ms smoothing
    centres = (np.arange(len(gain)) + 0.5) * frame
    return (x * np.interp(np.arange(x.shape[1]), centres, gain)[None, :]).astype(np.float32)


def finish(pool, x, sr, seconds, meta=None):
    """Trim, fade and sanity-check one generated sound. Returns float32 (2, n) at OUTPUT_RATE, or None."""
    meta = meta or {}
    x = np.asarray(x, dtype=np.float32)
    if x.ndim == 1:
        x = np.stack([x, x])
    x = x[:2]
    if x.shape[0] == 1:
        x = np.concatenate([x, x])
    x = _resample(x, sr, OUTPUT_RATE)
    x = x[:, : int(seconds * OUTPUT_RATE)]
    x = x - x.mean(axis=1, keepdims=True)
    if not np.all(np.isfinite(x)):
        return _reject("invalid samples")
    peak = float(np.abs(x).max())
    if peak < 1e-3:
        return _reject("silent")

    frame = int(0.02 * OUTPUT_RATE)
    if pool == "oneshots":
        x, cut_before_next = _single_hit(x)
        if x is None or x.shape[1] < int(0.08 * OUTPUT_RATE):
            return _reject("too short")
    rms = _frame_rms(x.mean(axis=0), frame)
    loudest = int(rms.argmax())

    if pool == "calls":
        # A call: clearly above its background, trimmed to where it is heard, background gated down.
        floor = float(np.percentile(rms, 10)) + 1e-9
        top = float(rms.max())
        if top < 6.0 * floor:
            return _reject("no clear call above the background")
        x = _gate_background(x, floor, top)
        heard = np.nonzero(rms > 0.1 * top)[0]
        start = max(0, (int(heard[0]) - 2) * frame)
        end = min(x.shape[1], (int(heard[-1]) + 8) * frame)
        x = x[:, start:end]
        if x.shape[1] < int(0.25 * OUTPUT_RATE):
            return _reject("too short")
        longest = int(5.5 * OUTPUT_RATE)
        fade = min(int(0.15 * OUTPUT_RATE), x.shape[1] // 4)
        if x.shape[1] > longest:
            x = x[:, :longest]
            fade = int(0.3 * OUTPUT_RATE)
        fade_in = int(0.005 * OUTPUT_RATE)
        x[:, :fade_in] *= np.linspace(0.0, 1.0, fade_in, dtype=np.float32)[None, :]
    elif pool == "oneshots":
        # A hit: starts near the beginning and dies away. Cut 300 ms after it falls 40 dB under its peak.
        if loudest > 0.6 * len(rms):
            return _reject("loudest part comes late")
        below = np.nonzero(rms[loudest:] < rms[loudest] * 0.01)[0]
        # -30 dB or louder at the end (a clip cut before a second hit already has its own fade)
        still_ringing = not cut_before_next and not len(below) and rms[-1] > 0.03 * rms[loudest]
        if still_ringing and x.shape[1] < int(0.5 * OUTPUT_RATE):
            return _reject("still ringing at the end")  # too short to fade out naturally
        end = (loudest + int(below[0]) + 15) * frame if len(below) else x.shape[1]
        x = x[:, : min(end, x.shape[1])]
        tail = _frame_rms(x.mean(axis=0), frame)
        if len(tail) > 5 and tail[-max(1, len(tail) // 5):].mean() > 0.5 * tail.max():
            return _reject("never decays")  # not a one-shot
        # The model's clip ended mid-sound (rustles, a ringing chime): let it die away instead of cutting.
        fade = min(int(0.25 * OUTPUT_RATE), x.shape[1] // 3) if still_ringing else min(int(0.03 * OUTPUT_RATE), x.shape[1] // 4)
    else:
        # A bed: continuous, no long silences, no splash or blast poking out of it
        # (calm ones peak at up to ~5x their median level; splashes and close birds at 10x or more get tamed).
        audible = np.nonzero(rms > rms.max() * 0.01)[0]
        x = x[:, : (int(audible[-1]) + 1) * frame]  # the model ends early sometimes: drop the silent tail
        rms = rms[: int(audible[-1]) + 1]
        if (rms < rms.max() * 0.01).mean() > 0.2 or x.shape[1] < 6 * OUTPUT_RATE:
            return _reject("gaps or too short")
        if rms.max() > 25 * np.median(rms):
            return _reject("a blast, not an ambience")
        # Birds belong to the calls (heard once, tuned to your key), not inside a looping texture.
        if meta.get("kind") != "life" and chirpiness(x) > 0.18:
            return _reject("something sings in it")
        x = _tame_peaks(x)
        fade = int(0.2 * OUTPUT_RATE)

    if fade > 0:
        x[:, -fade:] *= np.linspace(1.0, 0.0, fade, dtype=np.float32)[None, :]
    peak = float(np.abs(x).max())
    return (x * (0.9 / max(peak, 1e-9))).astype(np.float32)


def write_wav(path, x):
    pcm = (np.clip(x, -1.0, 1.0).T * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(OUTPUT_RATE)
        w.writeframes(pcm.tobytes())


def slug(text, limit=40):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")[:limit] or "sound"


def estimate_pitch(x):
    """The pitch of a tonal hit (a chime, a bowl, a tapped glass) in Hz, or 0 when it has none.
    The plugin uses it to nudge the hit onto the nearest note of the key you play in."""
    mono = x.mean(axis=0)
    start = int(0.03 * OUTPUT_RATE)  # past the attack click
    seg = mono[start : start + int(0.5 * OUTPUT_RATE)]
    if len(seg) < 2048:
        return 0.0
    n = max(32768, 1 << int(np.ceil(np.log2(len(seg)))))
    spec = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), n)) ** 2
    freqs = np.fft.rfftfreq(n, 1.0 / OUTPUT_RATE)
    k = int(np.argmax(np.where((freqs > 120) & (freqs < 4000), spec, 0.0)))
    w = max(2, int(round(freqs[k] * 0.015 / (OUTPUT_RATE / n))))
    # Tonal when one partial holds a good share of the energy (measured: rings 0.42-1.0, knocks and rustles < 0.25).
    if spec[k - w : k + w + 1].sum() < 0.35 * spec[freqs > 80].sum():
        return 0.0
    a, b, c = np.log(spec[k - 1 : k + 2] + 1e-30)
    offset = 0.5 * (a - c) / (a - 2 * b + c) if a - 2 * b + c != 0 else 0.0
    return round(float((k + offset) * OUTPUT_RATE / n), 2)


def estimate_call_pitch(x):
    """The pitch of a call in Hz (the median of its strongest tone while it sings), or 0 when it is
    not tonal (a woodpecker, a crow, a chattering squirrel). Bird songs glide, so the plugin only
    nudges the whole call (at most a semitone) to sit in your key."""
    spec, f = _spectrogram(x.mean(axis=0))
    band = (f > 250) & (f < 9000)
    energy = spec[:, band].sum(axis=1)
    loud = energy > 0.01 * energy.max()  # within 20 dB of the loudest moment
    if loud.sum() < 4:
        return 0.0
    s = spec[loud][:, band]
    fb = f[band]
    k = s.argmax(axis=1)
    i = np.arange(len(k))
    peak = s[i, k] + s[i, np.clip(k - 1, 0, s.shape[1] - 1)] + s[i, np.clip(k + 1, 0, s.shape[1] - 1)]
    tonal = peak > 0.3 * s.sum(axis=1)
    if tonal.sum() < max(3, 0.4 * len(k)):
        return 0.0
    return round(float(np.median(fb[k[tonal]])), 2)


def save_sound(folder, pool, name, prompt, seed, x, backend, extra=None):
    """Atomically adds one sound (+ its .json) to `folder`. Returns the wav path."""
    folder.mkdir(parents=True, exist_ok=True)
    stem = f"{int(time.time() * 1000)}-{random.randrange(1 << 16):04x}-{slug(name)}"
    meta = {"name": name, "prompt": prompt, "seed": seed, "pool": pool, "backend": backend,
            "seconds": round(x.shape[1] / OUTPUT_RATE, 2), "created": time.time()}
    meta.update(extra or {})
    if pool == "oneshots":
        meta["pitchHz"] = estimate_pitch(x)
    elif pool == "calls":
        meta["pitchHz"] = estimate_call_pitch(x)
    (folder / f"{stem}.json").write_text(json.dumps(meta))
    part = folder / f"{stem}.wav.part"
    write_wav(part, x)
    final = folder / f"{stem}.wav"
    os.replace(part, final)
    return final


def make_batch(backend, pool, rng, minor, log):
    """Returns ([(name, prompt, audio, meta)], seed, seconds taken)."""
    count = BATCH[pool]
    if pool == "oneshots":
        items = oneshot_prompts(rng, count)
    elif pool == "calls":
        items = call_prompts(rng, count)
    else:
        items = bed_prompts(rng, count, minor)
    seed = rng.randrange(1, 2**31 - 1)
    t0 = time.time()
    audio, sr = backend.generate([p for _, p, _, _ in items], [s for _, _, s, _ in items], seed)
    took = time.time() - t0
    finished = []
    for (name, prompt, seconds, meta), x in zip(items, audio):
        y = finish(pool, x, sr, seconds, meta)
        if y is None:
            log(f"  rejected: {name} ({REJECT_REASON[0]})")
        else:
            finished.append((name, prompt, y, meta))
    return finished, seed, took


# ---------------------------------------------------------------------------------------------
# The daemon

class Daemon:
    def __init__(self, root, backend_name, idle_exit):
        self.root = Path(root)
        self.backend_name = backend_name
        self.idle_exit = idle_exit
        self.pantry = {p: self.root / "pantry" / p for p in POOLS}
        self.demand_dir = self.root / "demand"
        self.status_path = self.root / "status.json"
        self.backend = None
        self.made = {p: 0 for p in POOLS}
        self.rejected = 0
        self.batch_seconds = None
        self.running = True
        self.rng = random.Random()

    def log(self, message):
        print(time.strftime("%H:%M:%S"), message, flush=True)

    def status(self, state, message="", **extra):
        info = {"state": state, "message": message, "pid": os.getpid(), "updated": time.time(),
                "backend": self.backend.name if self.backend else self.backend_name,
                "device": getattr(self.backend, "device", ""), "made": self.made,
                "rejected": self.rejected, "stock": self.stock(), "secondsPerBatch": self.batch_seconds}
        info.update(extra)
        tmp = self.status_path.with_suffix(".json.part")
        tmp.write_text(json.dumps(info))
        os.replace(tmp, self.status_path)

    def stock(self):
        return {p: len(list(self.pantry[p].glob("*.wav"))) for p in POOLS}

    def demands(self):
        now = time.time()
        active = []
        for f in self.demand_dir.glob("*.json"):
            try:
                d = json.loads(f.read_text())
            except (OSError, ValueError):
                continue
            age = now - float(d.get("updated", 0))
            if age > 3600:
                f.unlink(missing_ok=True)  # an instance that went away without cleaning up
            elif age <= DEMAND_MAX_AGE and d.get("active", False):
                active.append(d)
        return active

    def prune(self):
        for p in POOLS:
            files = sorted(self.pantry[p].glob("*.wav"))
            for f in files[: max(0, len(files) - MAX_STOCK[p])]:
                f.unlink(missing_ok=True)
                f.with_suffix(".json").unlink(missing_ok=True)
            for part in self.pantry[p].glob("*.part"):
                if time.time() - part.stat().st_mtime > 120:
                    part.unlink(missing_ok=True)
            for meta in self.pantry[p].glob("*.json"):
                if not meta.with_suffix(".wav").exists() and time.time() - meta.stat().st_mtime > 120:
                    meta.unlink(missing_ok=True)  # its sound was claimed

    def load_backend(self):
        self.status("loading", "loading the Stable Audio model")
        try:
            self.backend = FakeBackend(self.log) if self.backend_name == "fake" else StableAudioBackend(self.log)
            return True
        except Exception as e:  # noqa: BLE001 - report anything to the plugin
            text = f"{type(e).__name__}: {e}"
            self.log("model failed to load: " + text)
            self.log(traceback.format_exc())
            gated = any(k in text for k in ("GatedRepo", "401", "gated", "Unauthorized", "LocalEntryNotFound", "restricted"))
            if gated:
                self.status("needs-model", "Model not downloaded: accept the license at "
                            "huggingface.co/stabilityai/stable-audio-open-small, then run "
                            "generator/setup_generator.sh --model")
            else:
                self.status("error", text[:300])
            return False

    def run(self):
        for p in POOLS:
            self.pantry[p].mkdir(parents=True, exist_ok=True)
        self.demand_dir.mkdir(parents=True, exist_ok=True)
        if not self.load_backend():
            return 1

        last_demand = time.time()
        while self.running:
            demands = self.demands()
            now = time.time()
            if demands:
                last_demand = now
            elif now - last_demand > self.idle_exit:
                self.log("nobody is playing: stopping")
                break

            self.prune()
            stock = self.stock()
            want = {p: max([int(d.get("want", {}).get(p, DEFAULT_WANT[p])) for d in demands] or [0]) for p in POOLS}
            want = {p: min(want[p], MAX_STOCK[p]) for p in POOLS}
            deficit = {p: want[p] - stock[p] for p in POOLS}

            if not demands or max(deficit.values()) <= 0:
                self.status("idle" if not demands else "ready",
                            "waiting for you to play" if not demands else "pantry full")
                time.sleep(1.0)
                continue

            # Beds first when the bed stock is low (they matter most at startup), then whichever is shorter.
            if stock["beds"] < max(1, want["beds"] // 2) and deficit["beds"] > 0:
                pool = "beds"
            else:
                pool = max(POOLS, key=lambda p: deficit[p] / max(1, want[p]))

            minors = [d.get("minor") for d in demands if d.get("key")]
            minor = None if not minors else (sum(1 for m in minors if m) * 2 >= len(minors))
            self.status("generating", f"making {pool}")
            try:
                finished, seed, took = make_batch(self.backend, pool, self.rng, minor, self.log)
            except Exception as e:  # noqa: BLE001
                self.log("generation failed: " + traceback.format_exc())
                self.status("error", f"{type(e).__name__}: {e}"[:300])
                time.sleep(5.0)
                continue
            self.batch_seconds = round(took, 2) if self.batch_seconds is None else round(0.7 * self.batch_seconds + 0.3 * took, 2)
            for name, prompt, x, meta in finished:
                save_sound(self.pantry[pool], pool, name, prompt, seed, x, self.backend.name, meta)
                self.made[pool] += 1
            self.rejected += BATCH[pool] - len(finished)
            self.log(f"{pool}: {len(finished)}/{BATCH[pool]} in {took:.1f}s  ({', '.join(n for n, _, _, _ in finished)})")

        self.status("stopped", "")
        return 0

    def stop(self, *_):
        self.running = False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=str(DEFAULT_ROOT))
    ap.add_argument("--backend", choices=["stable-audio", "fake"], default="stable-audio")
    ap.add_argument("--idle-exit", type=float, default=300.0, help="seconds without a playing plugin before quitting")
    ap.add_argument("--warmup", action="store_true", help="load the model, make one batch of each, print timings")
    ap.add_argument("--make", metavar="DIR", help="generate sounds once into DIR/oneshots, DIR/beds and DIR/calls")
    ap.add_argument("--oneshots", type=int, default=12)
    ap.add_argument("--beds", type=int, default=6)
    ap.add_argument("--calls", type=int, default=8)
    ap.add_argument("--minor", choices=["yes", "no", "any"], default="any")
    args = ap.parse_args()

    def log(m):
        print(time.strftime("%H:%M:%S"), m, flush=True)

    if args.warmup or args.make:
        backend = FakeBackend(log) if args.backend == "fake" else StableAudioBackend(log)
        rng = random.Random()
        minor = {"yes": True, "no": False, "any": None}[args.minor]
        if args.warmup:
            for pool in POOLS:
                finished, _, took = make_batch(backend, pool, rng, minor, log)
                log(f"{pool}: {len(finished)}/{BATCH[pool]} usable in {took:.1f}s")
            return 0
        target = Path(args.make)
        for pool, count in (("oneshots", args.oneshots), ("beds", args.beds), ("calls", args.calls)):
            made = 0
            while made < count:
                finished, seed, took = make_batch(backend, pool, rng, minor, log)
                for name, prompt, x, meta in finished[: count - made]:
                    path = save_sound(target / pool, pool, name, prompt, seed, x, backend.name, meta)
                    log(f"{pool}: {path.name}")
                    made += 1
        return 0

    root = Path(args.root)
    root.mkdir(parents=True, exist_ok=True)
    lock = open(root / "daemon.lock", "w")
    for attempt in range(20):  # a previous daemon may be finishing its last batch
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except OSError:
            if attempt == 19:
                print("another generator is already running", flush=True)
                return 0
            time.sleep(0.1)
    try:
        os.nice(10)  # stay out of the way of the audio
    except OSError:
        pass

    daemon = Daemon(root, args.backend, args.idle_exit)
    signal.signal(signal.SIGTERM, daemon.stop)
    signal.signal(signal.SIGINT, daemon.stop)
    return daemon.run()


if __name__ == "__main__":
    sys.exit(main())
