class _Unused:
    def __init__(self, *a, **k):
        raise RuntimeError("torchaudio not installed; spectral Reverb unsupported")
Spectrogram = InverseSpectrogram = _Unused
