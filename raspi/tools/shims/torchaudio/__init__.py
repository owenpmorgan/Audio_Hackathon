# Minimal stand-in: DiffVox's fx.py imports torchaudio only for the unused
# spectral Reverb class. The real-time chain never touches it.
from . import transforms  # noqa
