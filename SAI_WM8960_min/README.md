# SAI_WM8960_min

The smallest version of the [SAI_WM8960](../SAI_WM8960/README.md) passthrough: mic -> WM8960
ADC -> SAI1 -> DMA -> CPU copy -> DMA -> SAI1 -> WM8960 DAC -> headphones. No console, no
debug tools. It exists to make the **real-time audio architecture** easy to read.

Same hardware and wiring as the full project (see its README). Speakers are muted, so use
headphones.

## Reading order

| File | What it is |
|---|---|
| `Core/Src/main.c` | Startup: clock, codec setup over I2C, start audio, then sleep |
| `Core/Src/audio.c` | **The real-time part.** SAI + DMA + ping-pong buffers, all at register level with `MODIFY_FIELD`. Start with the big comment at the top |
| `Core/Src/fx.c` | Basic effects (gain, soft clip, tremolo, wah, echo, chorus), one sample in, one out. Ported to C from the [Klang](https://github.com/nashaudio/klang) examples (Klang Open License 1.0, nash.audio). Chain them in `audio_process()` |
| `Core/Src/eq.c` | Biquad filters (RBJ cookbook: peak, low/high shelf, low/high pass) and a 3-band EQ, `fx_eq()`. Bands are set in `eq_init()` or with `eq_set_band()` |
| `Core/Src/specgate.c` | Spectral gate tuned for artefacts (bubbly, underwater warble): own FFT, overlap-add, knobs in the `sg_warble` preset. Adds 10.7 ms latency |
| `Core/Src/wm8960.c` | One-off codec register table, sent over I2C |
| `Core/Src/i2c.c` | HAL I2C1 plumbing with stuck-bus recovery (still 10 kHz, internal pull-ups) |
| `Core/Inc/reg.h` | `MODIFY_FIELD` |

HAL is only used for infrastructure (system clock, SysTick, I2C). The HAL SAI and UART
modules are switched off in `stm32f4xx_hal_conf.h`.

## The architecture in one paragraph

The codec is the I2S clock master, so it decides when every sample happens. SAI1 block B
follows its BCLK/LRCLK and shifts samples out to the DAC. Block A borrows the same clocks
and shifts samples in from the ADC. Two circular DMA streams move words between the SAI
FIFOs and two 512-word buffers without the CPU. Each buffer is split into two halves.
The RX stream interrupts every time it finishes a half (every 128 frames = 2.67 ms), and
the CPU then processes that half into the matching half of the TX buffer while both DMAs
work on the other half. The CPU must always finish within one half-period (the deadline);
mic-to-DAC latency is exactly one full buffer for every sample (256 frames = 5.33 ms).

## Where to put your own processing

`audio_process()` in `audio.c`. It gets 128 stereo frames in and writes 128 out. Samples
are 24-bit signed values right-aligned in 32-bit words: sign-extend with
`(int32_t)((uint32_t)x << 8) >> 8` before doing maths on them.

## LED

LD2 on = the codec didn't answer on I2C after 10 attempts. Off = running.
