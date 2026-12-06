> **Superseded.** The project now uses a Raspberry Pi 5 to compute settings and send coefficient
> packets to the FPGA over UART; the FPGA does all real-time audio. The Pmod I2S2 clocking notes
> below still apply. The UART link is specified in docs/UART_PROTOCOL.md.

# Artix-7 ↔ STM32F446 audio link — proposal for review

Status: **draft for the FPGA engineer**. Nothing here is fixed yet; items marked ❓ need a decision.

## Hardware

| Block | Part | Role |
|---|---|---|
| FPGA | Xilinx Artix-7 XC7A35T | clock master, codec I/O, later possibly delay/reverb DSP |
| Codec | Digilent Pmod I2S2: CS5343 ADC (line in), CS4344 DAC (line out) | 24-bit I2S |
| MCU | NUCLEO-F446RE (Cortex-M4F, 180 MHz, 128 KB SRAM, 512 KB flash) | vocal effects chain (dvx), reference analysis |

## Clocking

* One master clock in the FPGA, e.g. **49.152 MHz = 1024 × 48 kHz**. Everything is derived from it, so no ASRC is needed anywhere.
* Pmod I2S2: MCLK = 49.152 / 4 = **12.288 MHz** (256 × fs), LRCK = 48 kHz, SCLK = 3.072 MHz (64 × fs).
  The CS5343/CS4344 detect the MCLK/LRCK ratio themselves in slave mode. Please confirm against the datasheets.
* ❓ **The MCU link must run at 48 kHz.** At 96 kHz the F446 doesn't have the CPU for the chain (estimate ≈ 50–100 % at 96 kHz).
  If the FPGA core runs at a higher multiple, please decimate to 48 kHz before the MCU and interpolate after it.

## FPGA → MCU → FPGA audio link

Proposed: a second I2S-format bus, **FPGA master** (it drives SCK and WS), using two data lines.

| Signal | Direction | Notes |
|---|---|---|
| SCK (bit clock) 3.072 MHz | FPGA → MCU | |
| WS / FS (LRCK) 48 kHz | FPGA → MCU | |
| SD_TO_MCU | FPGA → MCU | slot L = line input (mono vocal), slot R = spare (see below) |
| SD_FROM_MCU | MCU → FPGA | slot L/R = processed stereo vocal |

* Frame: Philips I2S, 2 slots × 32 bits, **24-bit data, MSB first**, left-justified in the slot.
* MCU side: **SAI1 block A = receive (slave)** and **block B = transmit (synchronous slave)**, with circular DMA in 32-sample blocks.
  Pins are assigned in CubeMX and must land on the Nucleo morpho or Arduino headers. Both sides use 3.3 V LVCMOS.
* No MCLK is needed on the MCU link.
* ❓ Which input channel carries the vocal? A mono mic/line source on left only, or the sum L+R?
* ❓ Use for the spare slot R (FPGA → MCU): later this could carry a second source, or a status/level word.

## Latency budget (MCU portion)

| Stage | Samples @ 48 kHz | ms |
|---|---|---|
| DMA receive half-buffer | 32 | 0.67 |
| Processing (one block) | 32 | 0.67 |
| Compressor lookahead | 0–88 (preset-dependent, typically < 10) | 0–1.8 |
| **Total** | | **≈ 1.4–3.2 ms** + FPGA + codec |

## Input level ❓

The presets were fitted on vocals normalised to **−18 LUFS**, and compressor and expander thresholds are absolute dB values.
The line input therefore needs a known gain. Options are (a) a programmable gain register in the FPGA, set via the
control link, or (b) the MCU measures the level during a calibration capture and scales digitally. (b) is the current plan, with (a) as a nice-to-have.

## Control link ❓ (later)

Suggest a UART (e.g. 921600 bd) or SPI from the MCU to the FPGA for: input gain, bypass/mute, and later,
coefficient banks if the delay/reverb move into the FPGA (≈ 2.9 KB per preset).

## Possible later move into the FPGA (Phase 5)

The ping-pong delay needs up to 1 s of stereo history (2 × 48 000 samples). On the MCU it is capped at about 500 ms by RAM.
In the XC7A35T (50 × 36 Kb BRAM = 1.8 Mb), 2 × 48 000 × 16 bit = 1.54 Mb fits, but that is most of the BRAM.
At 18 bits it does not fit. The FDN reverb needs about 10 k samples plus 6 × 97-tap FIRs (≈ 28 M MAC/s, a few DSP48s).
Worth keeping in mind when budgeting BRAM.
