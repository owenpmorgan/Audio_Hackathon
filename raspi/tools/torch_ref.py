"""Helpers to drive the authors' DiffVox torch model as ground truth (host only)."""
import sys, json, yaml
from pathlib import Path
from functools import partial
import numpy as np, torch

DIFFVOX = Path(__file__).resolve().parents[2] / "ext" / "diffvox"
sys.path.insert(0, str(DIFFVOX))
try:  # real torchaudio if installed, otherwise a stub (only the unused spectral Reverb needs it)
    import torchaudio  # noqa: F401
except ImportError:
    sys.path.insert(0, str(Path(__file__).resolve().parent / "shims"))
from hydra.utils import instantiate  # noqa
from modules.utils import get_chunks, vec2statedict  # noqa


def load(preset_dir="presets/internal", config="presets/rt_config.yaml"):
    info = json.load(open(DIFFVOX / preset_dir / "info.json"))
    keys = info["params_keys"]
    shapes = [s if len(s) else [1] for s in info["params_original_shapes"]]
    *args, _ = get_chunks(keys, shapes)
    v2d = partial(vec2statedict, keys=keys, original_shapes=shapes,
                  selected_chunks=args[0], position=args[1], U_matrix_shape=args[2])
    cfg = yaml.safe_load(open(DIFFVOX / config))
    fx = instantiate(cfg["model"]).eval()
    ndim = {k: v.ndim for k, v in fx.state_dict().items()}
    to_sd = lambda x: {k: (v[0] if ndim[k] == 0 else v) for k, v in v2d(x).items()}
    g = np.load(DIFFVOX / preset_dir / "gaussian.npz")
    raw = np.load(DIFFVOX / preset_dir / "raw_params.npy")
    mask = np.load(DIFFVOX / preset_dir / "feature_mask.npy")
    presets = raw[:, mask]
    if (DIFFVOX / preset_dir / "train_index.npy").exists():
        presets = presets[np.load(DIFFVOX / preset_dir / "train_index.npy")]
    return dict(fx=fx, to_sd=to_sd, keys=keys, shapes=shapes, mean=g["mean"],
                cov=g["cov"], presets=presets)


def set_params(ref, vec):
    ref["fx"].load_state_dict(ref["to_sd"](torch.as_tensor(vec, dtype=torch.float32)), strict=False)
    return ref["fx"]
