#ifndef FX_H
#define FX_H

/* Basic effects, one sample in -> one sample out. Samples are float, full scale -1.0 .. +1.0.
 * Chain them in audio_process() by passing one's output into the next. See fx.c. */

#define FX_FS  48000.0f   /* sample rate, set by the codec (WM8960 LRCLK) */

float fx_gain(float x, float gain);                          /* 1.0 = unchanged, 2.0 = +6 dB */
float fx_softclip(float x, float drive);                     /* drive > 0: 1 = gentle, 5+ = fuzz */
float fx_tremolo(float x, float rate_hz, float depth);       /* depth 0 .. 0.5 (0.5 = full on/off) */
float fx_wah(float x, float freq_hz, float q, float rate_hz);/* auto-wah: top cutoff, resonance, sweep rate */
float fx_echo(float x, float time_s, float feedback);        /* time up to 0.4 s, feedback 0 .. <1 */
float fx_chorus(float x, float depth_ms);                    /* depth 0 .. 4 ms */

#endif /* FX_H */
