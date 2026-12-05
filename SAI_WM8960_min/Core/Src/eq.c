/*
 * eq.c - biquad filters and a basic multi-band EQ.
 *
 * WHAT A BIQUAD IS
 *   A second-order IIR filter: each output sample is a weighted mix of the current input,
 *   the previous two inputs and the previous two outputs:
 *
 *       y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]
 *
 *   Five numbers (b0 b1 b2 a1 a2) decide what it does: low-pass, high-pass, shelf, bell.
 *   A parametric EQ is just several of these in series, one per band.
 *
 * WHERE THE COEFFICIENTS COME FROM
 *   Robert Bristow-Johnson's "Audio EQ Cookbook" (the standard reference). From a type,
 *   a frequency, a gain in dB and a Q it gives the five coefficients. That needs sin, cos
 *   and pow, which are slow (and slower still at -O0), so it's done once in
 *   biquad_design(), outside the interrupt. The interrupt only runs biquad_process().
 *
 * HOW IT'S COMPUTED: Direct Form II Transposed
 *   The equation above needs four remembered values. DF2T rearranges it to need two (z1,
 *   z2) and behaves well in float:
 *       y  = b0*x + z1
 *       z1 = b1*x - a1*y + z2
 *       z2 = b2*x - a2*y
 *
 * CHANGING A BAND WHILE AUDIO RUNS
 *   eq_set_band() works out the new coefficients first, then copies them in with
 *   interrupts briefly off, so the audio interrupt never sees half-old, half-new
 *   coefficients (a half-updated biquad can blow up for a sample = a click). The state
 *   (z1, z2) is kept, so retuning is smooth unless the jump is huge.
 */
#include "eq.h"
#include "fx.h"          /* FX_FS */
#include "stm32f4xx.h"   /* __disable_irq / __enable_irq */
#include <math.h>

#define PI_F  3.14159265f

/* ============================================================================================
 *  BIQUAD
 * ============================================================================================ */

void biquad_design(biquad_t *bq, eq_type_t type, float freq_hz, float gain_db, float q)
{
    /* Keep the inputs where the formulas behave. */
    if (freq_hz < 10.0f)            freq_hz = 10.0f;
    if (freq_hz > 0.45f * FX_FS)    freq_hz = 0.45f * FX_FS;   /* stay under Nyquist (24 kHz) */
    if (q < 0.1f)                   q = 0.1f;

    float A     = powf(10.0f, gain_db / 40.0f);   /* sqrt of the linear gain */
    float w0    = 2.0f * PI_F * freq_hz / FX_FS;  /* centre frequency in radians per sample */
    float cw    = cosf(w0);
    float sw    = sinf(w0);
    float alpha = sw / (2.0f * q);
    float sA2a  = 2.0f * sqrtf(A) * alpha;        /* used by the shelves */

    float b0, b1, b2, a0, a1, a2;

    switch (type) {
    case EQ_PEAK:
        b0 = 1.0f + alpha * A;
        b1 = -2.0f * cw;
        b2 = 1.0f - alpha * A;
        a0 = 1.0f + alpha / A;
        a1 = -2.0f * cw;
        a2 = 1.0f - alpha / A;
        break;

    case EQ_LOWSHELF:   /* q = 0.707 gives the classic smooth shelf */
        b0 =        A * ((A + 1.0f) - (A - 1.0f) * cw + sA2a);
        b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw);
        b2 =        A * ((A + 1.0f) - (A - 1.0f) * cw - sA2a);
        a0 =             (A + 1.0f) + (A - 1.0f) * cw + sA2a;
        a1 =   -2.0f *  ((A - 1.0f) + (A + 1.0f) * cw);
        a2 =             (A + 1.0f) + (A - 1.0f) * cw - sA2a;
        break;

    case EQ_HIGHSHELF:
        b0 =         A * ((A + 1.0f) + (A - 1.0f) * cw + sA2a);
        b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw);
        b2 =         A * ((A + 1.0f) + (A - 1.0f) * cw - sA2a);
        a0 =              (A + 1.0f) - (A - 1.0f) * cw + sA2a;
        a1 =     2.0f *  ((A - 1.0f) - (A + 1.0f) * cw);
        a2 =              (A + 1.0f) - (A - 1.0f) * cw - sA2a;
        break;

    case EQ_LOWPASS:
        b0 = (1.0f - cw) * 0.5f;
        b1 =  1.0f - cw;
        b2 = (1.0f - cw) * 0.5f;
        a0 =  1.0f + alpha;
        a1 = -2.0f * cw;
        a2 =  1.0f - alpha;
        break;

    case EQ_HIGHPASS:
        b0 =  (1.0f + cw) * 0.5f;
        b1 = -(1.0f + cw);
        b2 =  (1.0f + cw) * 0.5f;
        a0 =   1.0f + alpha;
        a1 =  -2.0f * cw;
        a2 =   1.0f - alpha;
        break;

    default:            /* unknown type: pass straight through */
        b0 = 1.0f; b1 = b2 = a1 = a2 = 0.0f; a0 = 1.0f;
        break;
    }

    /* Normalise so a0 = 1 (the process step assumes it). */
    float inv = 1.0f / a0;
    bq->b0 = b0 * inv;
    bq->b1 = b1 * inv;
    bq->b2 = b2 * inv;
    bq->a1 = a1 * inv;
    bq->a2 = a2 * inv;
}

float biquad_process(biquad_t *bq, float x)
{
    float y = bq->b0 * x + bq->z1;
    bq->z1  = bq->b1 * x - bq->a1 * y + bq->z2;
    bq->z2  = bq->b2 * x - bq->a2 * y;
    return y;
}

/* ============================================================================================
 *  THE EQ: EQ_BANDS biquads in series
 * ============================================================================================ */

/* Starts as a plain passthrough (b0 = 1, everything else 0) until eq_init() runs. */
static biquad_t bands[EQ_BANDS] = {
    [0 ... EQ_BANDS - 1] = { .b0 = 1.0f },
};

/* The default EQ. Edit these, or call eq_set_band() from main after eq_init().
 *   band  type          freq Hz  gain dB   Q
 * Gain: + boosts, - cuts. Boosts add level: with a lot of boost, back off fx_gain or the
 * output clips. */
void eq_init(void)
{
    eq_set_band(0, EQ_LOWSHELF,   150.0f,  +6.0f, 0.707f);   /* bass */
    eq_set_band(1, EQ_PEAK,       800.0f,  -3.0f, 1.0f);     /* mids */
    eq_set_band(2, EQ_HIGHSHELF, 6000.0f,  +4.0f, 0.707f);   /* treble */
}

void eq_set_band(int band, eq_type_t type, float freq_hz, float gain_db, float q)
{
    if (band < 0 || band >= EQ_BANDS) return;

    biquad_t tmp = bands[band];                   /* the slow maths, with audio still running */
    biquad_design(&tmp, type, freq_hz, gain_db, q);

    __disable_irq();                              /* swap all five in one go */
    bands[band].b0 = tmp.b0;
    bands[band].b1 = tmp.b1;
    bands[band].b2 = tmp.b2;
    bands[band].a1 = tmp.a1;
    bands[band].a2 = tmp.a2;
    __enable_irq();
}

float fx_eq(float x)
{
    for (int i = 0; i < EQ_BANDS; i++)
        x = biquad_process(&bands[i], x);
    return x;
}
