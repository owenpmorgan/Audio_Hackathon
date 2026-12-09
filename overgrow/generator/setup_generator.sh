#!/bin/bash
# Installs Overgrow's local sound generator (Stable Audio Open Small via stable-audio-tools)
# into ~/Library/Application Support/Overgrow/Generator. Safe to run again.
#
#   generator/setup_generator.sh            create the Python env and install the code
#   generator/setup_generator.sh --model    also download the model (needs a Hugging Face login
#                                           with the stable-audio-open-small license accepted)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$HOME/Library/Application Support/Overgrow/Generator"
VENV="$ROOT/venv"
mkdir -p "$ROOT"

if ! command -v uv >/dev/null 2>&1; then
    echo "uv is needed (brew install uv)." >&2
    exit 1
fi

# stable-audio-tools 0.0.20 supports Python 3.10 only.
if [ ! -x "$VENV/bin/python" ]; then
    uv python install 3.10
    uv venv --python 3.10 "$VENV"
fi
uv pip install --python "$VENV/bin/python" "stable-audio-tools==0.0.20" "numpy<2" "pytorch_lightning==2.5.5"
# numpy<2: the pinned PyWavelets 1.4.1 needs NumPy 1.x. pytorch_lightning: imported by 0.0.20 even for inference.

# Some Python 3.10 wheels (SciPy's Fortran modules) don't load on recent macOS; repair them in place.
"$VENV/bin/python" "$HERE/fix_macos_binaries.py" "$VENV/lib/python3.10/site-packages"

# The daemon itself; the plugin runs this copy.
cp "$HERE/overgrow_gen.py" "$ROOT/overgrow_gen.py"
echo "Generator environment ready in $ROOT"

if [ "${1:-}" = "--model" ]; then
    "$VENV/bin/python" - <<'PY'
from huggingface_hub import snapshot_download
from huggingface_hub.errors import GatedRepoError, RepositoryNotFoundError
try:
    path = snapshot_download("stabilityai/stable-audio-open-small", allow_patterns=["*.json", "*.safetensors"])
    print("model ready:", path)
except (GatedRepoError, RepositoryNotFoundError) as e:
    raise SystemExit(
        "The model is gated: open https://huggingface.co/stabilityai/stable-audio-open-small, accept the license,\n"
        "then log in with:  \"$HOME/Library/Application Support/Overgrow/Generator/venv/bin/hf\" auth login\n"
        f"({type(e).__name__})")
PY
    # Loads the model once (this also fetches its T5 text encoder) and times a batch of each kind.
    "$VENV/bin/python" "$ROOT/overgrow_gen.py" --warmup
fi
