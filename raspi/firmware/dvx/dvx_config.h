/*
 * dvx_config.h - compile-time configuration for the DiffVox real-time chain.
 *
 * Defaults target an STM32F446 (Cortex-M4F, 128 KB SRAM) running everything
 * on-chip. Override any of these with -D on the compiler command line.
 */
#ifndef DVX_CONFIG_H
#define DVX_CONFIG_H

/* Sample rate the presets were fitted at. The coefficient designer assumes it. */
#ifndef DVX_SR
#define DVX_SR 44100
#endif

/* Largest block passed to dvx_process(). Must be < smallest FDN delay (949). */
#ifndef DVX_MAX_BLOCK
#define DVX_MAX_BLOCK 64
#endif

/*
 * Ping-pong delay capacity per channel, in samples. The model allows 100..1000 ms.
 * Presets with a longer delay are clamped to this length.
 *   22050 (500 ms) covers ~84 % of the 365 DiffVox presets
 *   44100 (1 s)    covers 100 %, needs external RAM (QSPI PSRAM / FPGA BRAM)
 */
#ifndef DVX_DELAY_MAX
#define DVX_DELAY_MAX 22050
#endif

/* Delay-line storage: 0 = float32, 1 = int16 (halves RAM, ~-84 dBFS noise floor) */
#ifndef DVX_DELAY_Q15
#define DVX_DELAY_Q15 1
#endif
#define DVX_DELAY_Q15_SCALE 8192.0f /* +/-4.0 full-scale headroom inside the loop */

/* FDN delay-line storage: 0 = float32 (35 KB), 1 = int16 (17 KB, >= 64 dB SNR vs float) */
#ifndef DVX_FDN_Q15
#define DVX_FDN_Q15 1
#endif

/* Compressor lookahead ring (power of two). Presets use <= 1.83 ms (81 samples). */
#ifndef DVX_LA_RING
#define DVX_LA_RING 128
#endif

/* Fixed model topology (rt_config.yaml) - do not change. */
#define DVX_N_PEQ     6
#define DVX_N_REVEQ   4
#define DVX_FDN_N     6
#define DVX_FDN_TAPS  97
#define DVX_N_PARAMS  130

#endif /* DVX_CONFIG_H */
