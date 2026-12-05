#ifndef EQ_H
#define EQ_H

/* Biquad filters and a small multi-band EQ built from them. See eq.c.
 *
 *   eq_init();                 once, in main(), before audio_start()
 *   x = fx_eq(x);              in audio_process(), like any other fx_ effect
 *   eq_set_band(...);          any time (from main), to retune a band
 */

typedef enum {
    EQ_PEAK,        /* bell: boost/cut around freq_hz, q = width (1 = about an octave and a half) */
    EQ_LOWSHELF,    /* boost/cut everything below freq_hz (bass knob) */
    EQ_HIGHSHELF,   /* boost/cut everything above freq_hz (treble knob) */
    EQ_LOWPASS,     /* remove above freq_hz; gain_db ignored */
    EQ_HIGHPASS,    /* remove below freq_hz; gain_db ignored */
} eq_type_t;

/* One second-order IIR filter: 5 coefficients plus 2 words of memory. */
typedef struct {
    float b0, b1, b2, a1, a2;   /* coefficients, already divided by a0 */
    float z1, z2;               /* state (Direct Form II Transposed) */
} biquad_t;

/* Work out coefficients (RBJ Audio EQ Cookbook). Uses sinf/cosf/powf, so call it from
 * main, not from the audio interrupt. Leaves the filter's state alone. */
void  biquad_design(biquad_t *bq, eq_type_t type, float freq_hz, float gain_db, float q);

/* Run one sample through. Cheap: 5 multiplies, 4 adds. Safe in the interrupt. */
float biquad_process(biquad_t *bq, float x);

/* ---- The ready-made EQ: EQ_BANDS biquads in series ---- */

#define EQ_BANDS  3

void  eq_init(void);                                  /* load the default bands (see eq.c) */
void  eq_set_band(int band, eq_type_t type, float freq_hz, float gain_db, float q);
float fx_eq(float x);                                 /* one sample through every band */

#endif /* EQ_H */
