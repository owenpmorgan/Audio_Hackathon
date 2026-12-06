/*
 * peq_model.c - bit-exact model of src/hdl/diffvox/biquad_cascade.vhd, plus a float reference.
 *
 * The VHDL must produce EXACTLY the integers this produces; the testbench checks that
 * sample by sample. The float version (unquantised coefficients, double maths) says how
 * much the fixed-point design itself costs.
 *
 *   peq_model coefs.txt peq_float.txt input.txt expected.txt [n_samples]
 *     coefs.txt     payload words from diffvox_pack.py --coefs (PEQ = first 30)
 *     peq_float.txt float coefficients from diffvox_pack.py --float
 *     input.txt     WRITTEN: test input, 24-bit signed, one per line
 *     expected.txt  WRITTEN: fixed-point output, one per line
 *
 * FIXED-POINT DEFINITION (shared with the RTL)
 *   samples        signed 24-bit (Q1.23)
 *   coefficients   signed 32-bit Q4.28, a0 = 1
 *   per stage, Direct Form I with first-order error feedback:
 *     acc = e + b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2          (64-bit)
 *     y   = acc >> 28                                           (arithmetic = floor)
 *     e   = acc - (y << 28)                                     (0 .. 2^28-1, kept for next sample)
 *     if y outside 24 bits: saturate y, e = 0
 *     x2 = x1; x1 = x; y2 = y1; y1 = y; next stage's x = y
 *   Feeding the discarded fraction e back in next sample ("error feedback") stops rounding
 *   noise being amplified by poles near z = 1 (the 18 Hz high-pass, the 30 Hz shelf).
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>

#define STAGES  6
#define FRAC    28
#define S24_MAX ((1 << 23) - 1)
#define S24_MIN (-(1 << 23))

typedef struct { int32_t b0, b1, b2, a1, a2; int32_t x1, x2, y1, y2; int64_t e; } bq_fix;
typedef struct { double b0, b1, b2, a1, a2; double x1, x2, y1, y2; } bq_flt;

static int32_t bq_fix_run(bq_fix *s, int32_t x)
{
    int64_t acc = s->e
                + (int64_t)s->b0 * x + (int64_t)s->b1 * s->x1 + (int64_t)s->b2 * s->x2
                - (int64_t)s->a1 * s->y1 - (int64_t)s->a2 * s->y2;
    int64_t y = acc >> FRAC;                         /* gcc: arithmetic shift = floor */
    int64_t e = acc - (y << FRAC);
    if (y > S24_MAX) { y = S24_MAX; e = 0; }
    if (y < S24_MIN) { y = S24_MIN; e = 0; }
    s->e = e;
    s->x2 = s->x1; s->x1 = x;
    s->y2 = s->y1; s->y1 = (int32_t)y;
    return (int32_t)y;
}

static double bq_flt_run(bq_flt *s, double x)
{
    double y = s->b0 * x + s->b1 * s->x1 + s->b2 * s->x2 - s->a1 * s->y1 - s->a2 * s->y2;
    s->x2 = s->x1; s->x1 = x; s->y2 = s->y1; s->y1 = y;
    return y;
}

/* Deterministic test signal: a log sine sweep 20 Hz - 20 kHz, a quiet low-frequency tone
 * (where noise from the low poles would show) and a little noise, about -6 dBFS peak. */
static int32_t test_input(int n, int total)
{
    static uint32_t r = 12345;
    double t = (double)n / 44100.0, T = (double)total / 44100.0;
    double k = log(20000.0 / 20.0);
    double sweep = sin(2 * M_PI * 20.0 * T / k * (exp(t / T * k) - 1.0));
    double low = 0.05 * sin(2 * M_PI * 40.0 * t);
    r = r * 1664525u + 1013904223u;
    double noise = 0.01 * ((double)(r >> 8) / 16777216.0 - 0.5);
    double v = 0.4 * sweep + low + noise;
    return (int32_t)lrint(v * 8388607.0);
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: %s coefs.txt peq_float.txt input.txt expected.txt [n]\n", argv[0]);
        return 1;
    }
    int n_samples = argc > 5 ? atoi(argv[5]) : 4410;

    bq_fix fx[STAGES] = {0};
    bq_flt fl[STAGES] = {0};
    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }
    for (int i = 0; i < STAGES; i++) {
        long v[5];
        for (int j = 0; j < 5; j++) if (fscanf(f, "%ld", &v[j]) != 1) { fprintf(stderr, "short coefs\n"); return 1; }
        fx[i].b0 = v[0]; fx[i].b1 = v[1]; fx[i].b2 = v[2]; fx[i].a1 = v[3]; fx[i].a2 = v[4];
    }
    fclose(f);
    f = fopen(argv[2], "r");
    if (!f) { perror(argv[2]); return 1; }
    for (int i = 0; i < STAGES; i++)
        if (fscanf(f, "%lf %lf %lf %lf %lf", &fl[i].b0, &fl[i].b1, &fl[i].b2, &fl[i].a1, &fl[i].a2) != 5) {
            fprintf(stderr, "short float coefs\n"); return 1;
        }
    fclose(f);

    FILE *fin = fopen(argv[3], "w"), *fout = fopen(argv[4], "w");
    double err2 = 0, sig2 = 0;
    for (int n = 0; n < n_samples; n++) {
        int32_t x = test_input(n, n_samples);
        int32_t y = x;
        double yf = x / 8388608.0;
        for (int i = 0; i < STAGES; i++) {
            y = bq_fix_run(&fx[i], y);
            yf = bq_flt_run(&fl[i], yf);
        }
        fprintf(fin, "%d\n", x);
        fprintf(fout, "%d\n", y);
        double e = y / 8388608.0 - yf;
        err2 += e * e; sig2 += yf * yf;
    }
    fclose(fin); fclose(fout);
    printf("%d samples: fixed-point vs float error %.1f dB below signal\n",
           n_samples, 10 * log10(err2 / sig2));
    return 0;
}
