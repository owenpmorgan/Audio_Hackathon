# dvx — DiffVox vocal-effects style transfer on STM32F446 (+ Artix-7)

Embedded port of *Improving Inference-Time Optimisation for Vocal Effects Style Transfer
with a Gaussian Prior* (Yu et al., WASPAA 2025) and the DiffVox effects model
([SonyResearch/diffvox](https://github.com/SonyResearch/diffvox),
[HF Space](https://huggingface.co/spaces/yoyolicoris/diffvox-ito)).

## The key split

The paper's system has two halves with very different costs:

| | **Estimation** (reference → 130 parameters θ*) | **Rendering** (θ* applied to live input) |
|---|---|---|
| Paper | 1000 Adam steps; each renders 11 s segments through a differentiable chain, embeds them (AFx-Rep CNN / MFCC / MIR), backpropagates | Fixed DSP chain: 6 biquads, compressor, ping-pong delay, 6-line FDN reverb |
| Runs | once per reference | continuously, real time |
| Fits F446? | Not as published: backprop memory and the AFx-Rep CNN alone far exceed 128 KB / 512 KB | **Yes**: ~113 KB state, about 30–50 % CPU (estimate below) |

Estimation needs **both** the reference *and* a few seconds of the raw input it
will be applied to (x̃ in the paper). In this platform that is a capture from the
FPGA line input.

## Target architecture

```
          line in ─▶ Artix-7 ──I2S/SAI (mono, 44.1 kHz)──▶ STM32F446 ──▶ dvx_process()
                    (codec, level                          │  ▲               │
                     norm, later:                          │  │ coefs (.dvx)  ▼
                     delay+FDN)   ◀──I2S/SAI (stereo)──────┘  │          stereo out
                                                              │
     reference.wav ─▶ SD card / USB ─▶ estimation ────────────┘
                       (Phase 2: host PC runs ito.py · Phase 4: on-device "ITO-lite")
```

## Phases

| Phase | Deliverable | Status |
|---|---|---|
| 0 | Golden numpy model, verified vs authors' torch code. Portable C renderer, coefficient exporter, host tests | **done** |
| 1 | STM32F446 bring-up: CubeMX project, full-duplex I2S/SAI DMA (FPGA or codec as clock master), dvx running the prior-mean preset, DWT cycle measurement, UART/SD loading of `.dvx` blobs | next |
| 2 | Host-assisted style transfer: board captures raw input to SD; PC runs the authors' `ito.py` (AFx-Rep, α=0.1, the paper's best) on reference + capture → `export_coefs.py` → blob → board | |
| 3 | On-device coefficient designer (C port of `decode()`/`design()`: sigmoid maps, RBJ biquads, `firwin2`, 6×6 `expm`), so the board accepts 130 raw params. Parameter smoothing, input level normaliser (presets assume −18 LUFS) | |
| 4 | On-device estimation "ITO-lite": MIR-feature encoder (streamed moments), MAP objective with the Gaussian prior restricted to its top PCA directions (19 dims = 80 % variance, 31 = 90 %), gradient-free optimiser (CMA-ES/SPSA) rendering short excerpts with the same dvx engine. Real-time RAM is reused during analysis | |
| 5 | FPGA integration: Artix-7 owns codec I/O; optionally takes over delay+FDN (BRAM lifts the 500 ms delay cap and frees M4 CPU) | |

## What's here

```
golden/dvx_golden.py        numpy reference: decode(θ) → design() → render()   (no torch)
golden/testsig.py           deterministic synthetic test signal
golden/test_vs_torch.py     golden vs SonyResearch/diffvox (needs torch stack)
golden/test_c_vs_golden.py  C library vs golden (numpy/scipy only)
tools/export_coefs.py       θ (mean / preset / ito.py output) → .dvx blob + C header
tools/render_wav.py         WAV in → C library (or golden) → stereo WAV out, for listening
tools/torch_ref.py          drives the authors' model as ground truth (host only)
firmware/dvx/               portable C99 library: dvx.h, dvx.c, dvx_config.h
firmware/dvx/dvx_default_preset.h   prior-mean coefficients as a const dvx_coefs_t (generated)
firmware/bench/             benchmark that runs identically on PC and Nucleo (+ STM32 glue)
firmware/host_test/         host harnesses: render, bench, header check
docs/FPGA_INTERFACE.md      proposed Artix-7 ↔ STM32 audio link (superseded: Pi 5 + UART plan)
pi/                         Raspberry Pi 5: setup, timing benchmark, UART test (see pi/README_PI.md)
pi/match.py                 style transfer: reference WAV + dry WAV → settings → coefficient packet (+ UART)
pi/encoders.py              MFCC / MIR style fingerprints without torchaudio
pi/make_test_wavs.py        synthetic dry/reference pair for smoke tests
pi/find_extreme_refs.py     rank the 365 presets by how drastic they sound; render the top N as references
pi/fpga_link.py             Pi ↔ FPGA UART link: ping, verify (write + CRC + readback + commit), bypass; emu:// emulator
pi/dvx_proto.py             protocol v1 framing + software FPGA model
tools/dvx_bank.py           48 kHz coefficient bank layout v2 (single source of truth)
tools/dvx_inspect.py        decode a bank back into Hz / dB / ms and verify it
docs/UART_PROTOCOL.md       our protocol v1 (with readback) + signal-flow spec + staged bring-up
docs/ARTY_FRAME_PROPOSAL.md fills the FPGA team's diffvox_pack.py frame: formats for its provisional sections
pi/arty_link.py             builds/sends the FPGA team's frame (all 732 words), cross-checks with their script
```

## Testing

### Setup (PC)

```
work/
├── dvx/              ← this project
└── ext/diffvox/      ← git clone https://github.com/SonyResearch/diffvox ext/diffvox
```
Python ≥ 3.10 with `pip install numpy scipy`, plus a C compiler (gcc/clang; on Windows use WSL or MSYS2).
PyTorch is **not** needed except for test 4.

### 1. Host test suite: `make test`
Pass if **all** of these hold:
* `header vs blob: identical`
* every row's `f32/1s` ≥ 60 dB (on-chip column is informational; expect 60–90 dB)
* `PASS` after the table
* bench ends with `RESULT: PASS` and prints
  `checksum: rmsL=0.057378 rmsR=0.057392 peak=0.403541` (last digit may vary by compiler)

### 2. Listen: `tools/render_wav.py`
```
make
python3 tools/render_wav.py dry_vocal.wav out_mean.wav             # prior-mean ("Mean" baseline)
python3 tools/render_wav.py dry_vocal.wav out_p37.wav --preset 37  # any of 0..364
python3 tools/render_wav.py dry_vocal.wav out_gold.wav --preset 37 --golden
python3 tools/export_coefs.py --preset 37 -o build/p37.dvx --print # see the settings in Hz/dB/ms
```
Use a **dry** (unprocessed) vocal. Pass: sounds like a plausibly mixed vocal (EQ,
compression, slapback/echo, reverb), with no clicks, no runaway feedback, no digital noise
in the reverb tail. The C and `--golden` renders should be indistinguishable (≈ 70+ dB SNR).
Presets with long delays are clamped to 500 ms in the C build (a warning is printed).

### 3. On the Nucleo-F446RE: benchmark (no audio hardware needed)
1. STM32CubeIDE → New STM32 project → board NUCLEO-F446RE, defaults (USART2 = ST-Link VCP).
   Clock tree: HCLK 180 MHz.
2. Add `firmware/dvx/*` and `firmware/bench/*` to `Core/Src` / `Core/Inc` (or add as source folders).
3. Project → Properties → C/C++ Build → Settings → MCU GCC Compiler → Optimization: `-O2`.
4. In `main.c`, `/* USER CODE BEGIN 2 */` add `extern void dvx_bench_main(void); dvx_bench_main();`
5. Build, flash, open the ST-Link virtual COM port at 115200 8N1, press reset.

Pass if:
* `checksum:` matches the PC value to 4 significant digits (FMA/libm differences are fine)
* `RESULT: PASS`
* `load avg` < 60 % (48 kHz budget). Above 100 % means it cannot run in real time yet

If the linker reports RAM overflow, add `-DDVX_DELAY_MAX=16000` (≈ 360 ms) to the compiler defines.

### 4. Optional: re-validate against the authors' torch code
`pip install torch torchcomp torchlpc numba hydra-core pyyaml torch_fftconv` then
`python3 golden/test_vs_torch.py`. Pass: `SNR exact` ≥ 70 dB and `SNR rt` ≥ 45 dB on every row.

## Verification (Phase 0)

| Check | Result |
|---|---|
| Golden vs authors' torch model, prior mean + 5 presets, non-causal lookahead | 73–82 dB SNR, max abs err ≤ 5.2e-5 (float32 limit) |
| Causal (firmware) lookahead vs torch | 48–62 dB SNR (linear-interpolated sub-sample lookahead) |
| C, float, 1 s delay vs golden causal | 71–91 dB SNR |
| C, default on-chip config (int16 delay & FDN) vs golden | 64–87 dB SNR |
| Block sizes 1/17/32/64 | bit-identical output |
| Preset with 993 ms delay | clamped to 500 ms, flagged, stable |

## Memory (default config)

| Item | Bytes |
|---|---|
| Ping-pong delay, 2 × 22050 × int16 (500 ms cap) | 88 200 |
| FDN lines, 8648 × int16 | 17 296 |
| FDN FIR history, 6 × 160 × f32 | 3 840 |
| Coefficient bank (copy) | 2 876 |
| Lookahead ring + filter states | ~700 |
| **dvx_t total** | **112 896** |

That leaves ~15 KB of the 128 KB SRAM for stack, DMA buffers and FatFS, which is tight.
Delay coverage across the 365 presets: 250 ms → 44 %, 500 ms → 84 %, 1 s → 100 %.
Ways to reach full coverage: an 8 MB QSPI PSRAM on the F446 (block-sequential access fits
QUADSPI indirect mode), or moving the delay to Artix-7 BRAM (Phase 5).

## CPU estimate (Cortex-M4F @ 180 MHz, 44.1 kHz → 4082 cycles/sample)

| Stage | MACs/sample | Plain C | CMSIS-DSP + fast log/exp |
|---|---|---|---|
| 6 PEQ biquads | 30 | ~80 | ~50 |
| Compressor (log10f + expf) | — | ~300 | ~50 |
| Lookahead + ping-pong delay | 10 | ~50 | ~40 |
| FDN absorption FIRs 6 × 97 | 582 | ~1300 | ~750 |
| FDN U / b / c, int16 I/O | 60 | ~150 | ~100 |
| Reverb EQ 2 × 4 biquads | 40 | ~100 | ~70 |
| **Total** | | **~2000 (≈ 49 %)** | **~1050 (≈ 26 %)** |

These are estimates; Phase 1 replaces them with DWT cycle counts measured on the board.

## Known deviations from the paper's model

* Compressor lookahead is causal: audio is delayed by ceil(L) samples (≤ 82 in all
  presets), and the gain is interpolated linearly instead of the 706-tap truncated sinc.
* Delay length is clamped to `DVX_DELAY_MAX`. int16 storage is used in the delay and FDN loops.
* Coefficients are designed for 44.1 kHz. A 48 kHz pipeline needs a re-design step (Phase 3).
