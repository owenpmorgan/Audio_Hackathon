/*
 * diffvox_model.c - bit-exact model of src/hdl/diffvox (PEQ -> ping-pong delay -> dry mix),
 * plus a float reference.
 *
 * The VHDL must produce EXACTLY the integers this produces; the testbenches check that
 * sample by sample. The float version (unquantised coefficients, double maths, the delay
 * written as DiffVox's rt_delay, the mix as SendFXsAndSum) says how much the fixed-point
 * design itself costs.
 *
 *   diffvox_model chain coefs.txt float.txt input.txt expected.txt [n_samples [float_out.txt]]
 *     coefs.txt     payload words from diffvox_pack.py --coefs
 *     float.txt     float coefficients from diffvox_pack.py --float
 *     input.txt     WRITTEN: test input, 24-bit signed, one per line
 *     expected.txt  WRITTEN: fixed-point output "L R", one sample per line
 *     float_out.txt WRITTEN (optional): float "x out_L out_R" per line (x = PEQ output, the
 *                   input of the delay and of the dry path), full scale = 1.0
 *
 *   diffvox_model delay d_max script.txt expected.txt
 *     Runs the delay stage alone (tb_pingpong_delay). script.txt lines:
 *       c w0 .. w15   load the 16 DELAY words, used from the next sample on
 *       x v           one input sample; writes "L R" to expected.txt
 *     d_max is the line length the RTL is built with (DELAY_MAX_SAMPLES).
 *
 *   diffvox_model mix script.txt expected.txt
 *     Runs the mix stage alone (tb_dry_mix). script.txt lines:
 *       m w0 .. w7          load the 8 MIX words, used from the next sample on
 *       x dry wet_l wet_r   one sample; writes "L R" to expected.txt
 *
 * FIXED-POINT DEFINITION (shared with the RTL)
 *   samples        signed 24-bit (Q1.23)
 *   coefficients   signed 32-bit Q4.28, a0 = 1
 *   biquad         Direct Form I with first-order error feedback:
 *     acc = e + b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2          (64-bit)
 *     y   = acc >> 28                                           (arithmetic = floor)
 *     e   = acc - (y << 28)                                     (0 .. 2^28-1, kept for next sample)
 *     if y outside 24 bits: saturate y, e = 0
 *     x2 = x1; x1 = x; y2 = y1; y1 = y
 *   PEQ            6 biquads in series (PK1 PK2 LS HS LP HP)
 *   ping-pong delay, x = PEQ output, lines L and R of length D, pointer p:
 *     D  = clamp(word 0, 1, d_max); if p >= D: p = 0         (a new D keeps the lines)
 *     yL = L[p], yR = R[p]
 *     sL = biquad_L(yL), sR = biquad_R(yR)                     (words 1-5: b*feedback, a1, a2)
 *     L[p] = sat24(x + sR), R[p] = sat24(sL)                   (cross-feed: ping-pong)
 *     outL = sat24((gLO*yL + gLE*yR) >> 28), outR = sat24((gRO*yL + gRE*yR) >> 28)   (floor)
 *     p = p + 1 < D ? p + 1 : 0
 *   mix (DiffVox SendFXsAndSum with pan_direct; the FDN, when it exists, adds its output here):
 *     L = sat24(((gDL * x) >> 28) + outL), R = sat24(((gDR * x) >> 28) + outR)   (floor)
 *     gDL, gDR = MIX words 1, 2; word 0 (delay-to-FDN send) is not used yet
 *   Error feedback stops rounding noise being amplified by poles near z = 1 (the 18 Hz
 *   high-pass, the 30 Hz shelf).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define STAGES      6
#define FRAC        28
#define S24_MAX     ((1 << 23) - 1)
#define S24_MIN     (-(1 << 23))
#define PEQ_WORDS   30
#define DELAY_WORDS 16
#define DMAX_LIMIT  (1 << 20)
/* From LAYOUT / DELAY_MAX_SAMPLES in diffvox_pack.py; sim/gen_diffvox_vectors.py passes them
 * with -D so they can't drift. */
#ifndef DELAY_BASE
#define DELAY_BASE  46
#endif
#ifndef MIX_BASE
#define MIX_BASE    724
#endif
#define MIX_WORDS   8
#ifndef DELAY_MAX_SAMPLES
#define DELAY_MAX_SAMPLES 22050
#endif

typedef struct { int32_t b0, b1, b2, a1, a2; int32_t x1, x2, y1, y2; int64_t e; } bq_fix;
typedef struct { double b0, b1, b2, a1, a2; double x1, x2, y1, y2; } bq_flt;

static int32_t sat24(int64_t v)
{
    return v > S24_MAX ? S24_MAX : v < S24_MIN ? S24_MIN : (int32_t)v;
}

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

/* ------------------------------------------------------------------ ping-pong delay, fixed */
typedef struct {
    int32_t w[DELAY_WORDS];             /* DELAY section of the payload */
    int32_t *L, *R;
    int d_max, p;
    bq_fix fl, fr;                      /* feedback filters; coefficients copied from w each sample */
} dly_fix;

static void dly_fix_init(dly_fix *d, int d_max)
{
    memset(d, 0, sizeof *d);
    d->d_max = d_max;
    d->L = calloc(d_max, sizeof *d->L);
    d->R = calloc(d_max, sizeof *d->R);
}

static void dly_fix_run(dly_fix *d, int32_t x, int32_t *out_l, int32_t *out_r)
{
    int D = d->w[0] < 1 ? 1 : d->w[0] > d->d_max ? d->d_max : d->w[0];
    if (d->p >= D) d->p = 0;
    bq_fix *f[2] = { &d->fl, &d->fr };
    for (int c = 0; c < 2; c++) {
        f[c]->b0 = d->w[1]; f[c]->b1 = d->w[2]; f[c]->b2 = d->w[3]; f[c]->a1 = d->w[4]; f[c]->a2 = d->w[5];
    }
    int32_t yl = d->L[d->p], yr = d->R[d->p];
    int32_t sl = bq_fix_run(&d->fl, yl), sr = bq_fix_run(&d->fr, yr);
    d->L[d->p] = sat24((int64_t)x + sr);
    d->R[d->p] = sl;
    *out_l = sat24(((int64_t)d->w[6] * yl + (int64_t)d->w[7] * yr) >> FRAC);
    *out_r = sat24(((int64_t)d->w[8] * yl + (int64_t)d->w[9] * yr) >> FRAC);
    d->p = d->p + 1 < D ? d->p + 1 : 0;
}

/* ------------------------------------------------------------------ mix, fixed */
static void mix_fix_run(const int32_t *w, int32_t x, int32_t wl, int32_t wr, int32_t *out_l, int32_t *out_r)
{
    *out_l = sat24((((int64_t)w[1] * x) >> FRAC) + wl);
    *out_r = sat24((((int64_t)w[2] * x) >> FRAC) + wr);
}

/* ------------------------------------------------------------------ ping-pong delay, float
 * DiffVox modules/rt.py rt_delay (transposed direct form II, buffer of D + 1, write at
 * read + D), then RealTimeDelay's gain and odd/even panning. */
typedef struct {
    int D, rp;
    double b0, b1, b2, a1, a2, g[4];
    double *buf[2], bq[2][2];
} dly_flt;

static void dly_flt_init(dly_flt *d, const double *c)   /* c = D, b0 b1 b2 a1 a2, gLO gLE gRO gRE */
{
    memset(d, 0, sizeof *d);
    d->D = (int)c[0];
    d->b0 = c[1]; d->b1 = c[2]; d->b2 = c[3]; d->a1 = c[4]; d->a2 = c[5];
    for (int i = 0; i < 4; i++) d->g[i] = c[6 + i];
    d->buf[0] = calloc(d->D + 1, sizeof(double));
    d->buf[1] = calloc(d->D + 1, sizeof(double));
}

static void dly_flt_run(dly_flt *d, double x, double *out_l, double *out_r)
{
    int n = d->D + 1;
    double y[2], s[2];
    for (int c = 0; c < 2; c++) {
        y[c] = d->buf[c][d->rp];
        s[c] = d->bq[c][0] + d->b0 * y[c];
        d->bq[c][0] = d->bq[c][1] + d->b1 * y[c] - d->a1 * s[c];
        d->bq[c][1] = d->b2 * y[c] - d->a2 * s[c];
    }
    int wp = (d->rp + d->D) % n;
    d->buf[0][wp] = s[1] + x;
    d->buf[1][wp] = s[0];
    d->rp = (d->rp + 1) % n;
    *out_l = d->g[0] * y[0] + d->g[1] * y[1];
    *out_r = d->g[2] * y[0] + d->g[3] * y[1];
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

static int chain(int argc, char **argv)
{
    if (argc < 6) {
        fprintf(stderr, "usage: %s chain coefs.txt float.txt input.txt expected.txt [n [float_out.txt]]\n", argv[0]);
        return 1;
    }
    int n_samples = argc > 6 ? atoi(argv[6]) : 4410;

    long words[MIX_BASE + MIX_WORDS];
    FILE *f = fopen(argv[2], "r");
    if (!f) { perror(argv[2]); return 1; }
    for (int i = 0; i < MIX_BASE + MIX_WORDS; i++)
        if (fscanf(f, "%ld", &words[i]) != 1) { fprintf(stderr, "short coefs\n"); return 1; }
    fclose(f);
    int32_t mixw[MIX_WORDS];
    for (int i = 0; i < MIX_WORDS; i++) mixw[i] = (int32_t)words[MIX_BASE + i];

    bq_fix fx[STAGES] = {0};
    bq_flt fl[STAGES] = {0};
    for (int i = 0; i < STAGES; i++) {
        long *v = &words[5 * i];
        fx[i].b0 = v[0]; fx[i].b1 = v[1]; fx[i].b2 = v[2]; fx[i].a1 = v[3]; fx[i].a2 = v[4];
    }
    dly_fix dx;
    dly_fix_init(&dx, DELAY_MAX_SAMPLES);
    for (int i = 0; i < DELAY_WORDS; i++) dx.w[i] = (int32_t)words[DELAY_BASE + i];

    double fc[PEQ_WORDS + 12];
    f = fopen(argv[3], "r");
    if (!f) { perror(argv[3]); return 1; }
    for (int i = 0; i < PEQ_WORDS + 12; i++)
        if (fscanf(f, "%lf", &fc[i]) != 1) { fprintf(stderr, "short float coefs\n"); return 1; }
    fclose(f);
    for (int i = 0; i < STAGES; i++) {
        double *v = &fc[5 * i];
        fl[i].b0 = v[0]; fl[i].b1 = v[1]; fl[i].b2 = v[2]; fl[i].a1 = v[3]; fl[i].a2 = v[4];
    }
    dly_flt dl;
    dly_flt_init(&dl, &fc[PEQ_WORDS]);

    FILE *fin = fopen(argv[4], "w"), *fout = fopen(argv[5], "w");
    FILE *fflt = argc > 7 ? fopen(argv[7], "w") : NULL;
    double perr2 = 0, psig2 = 0, derr2 = 0, dsig2 = 0;
    for (int n = 0; n < n_samples; n++) {
        int32_t x = test_input(n, n_samples);
        int32_t y = x;
        double yf = x / 8388608.0;
        for (int i = 0; i < STAGES; i++) {
            y = bq_fix_run(&fx[i], y);
            yf = bq_flt_run(&fl[i], yf);
        }
        double e = y / 8388608.0 - yf;
        perr2 += e * e; psig2 += yf * yf;

        int32_t ol, orr, wl, wr;
        double fol, forr;
        dly_fix_run(&dx, y, &wl, &wr);
        mix_fix_run(mixw, y, wl, wr, &ol, &orr);
        dly_flt_run(&dl, yf, &fol, &forr);
        fol += fc[PEQ_WORDS + 10] * yf;                 /* SendFXsAndSum: Panning(x) + delay(x) */
        forr += fc[PEQ_WORDS + 11] * yf;
        fprintf(fin, "%d\n", x);
        fprintf(fout, "%d %d\n", ol, orr);
        if (fflt) fprintf(fflt, "%.17g %.17g %.17g\n", yf, fol, forr);
        double el = ol / 8388608.0 - fol, er = orr / 8388608.0 - forr;
        derr2 += el * el + er * er; dsig2 += fol * fol + forr * forr;
    }
    fclose(fin); fclose(fout);
    if (fflt) fclose(fflt);
    printf("%d samples: fixed-point vs float error, PEQ %.1f dB, PEQ + delay + mix %.1f dB below signal\n",
           n_samples, 10 * log10(perr2 / psig2), 10 * log10(derr2 / dsig2));
    return 0;
}

static int delay_only(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: %s delay d_max script.txt expected.txt\n", argv[0]);
        return 1;
    }
    int d_max = atoi(argv[2]);
    if (d_max < 1 || d_max > DMAX_LIMIT) { fprintf(stderr, "bad d_max\n"); return 1; }
    dly_fix d;
    dly_fix_init(&d, d_max);
    FILE *fs = fopen(argv[3], "r"), *fo = fopen(argv[4], "w");
    if (!fs || !fo) { perror("open"); return 1; }
    char cmd[2];
    int n = 0;
    while (fscanf(fs, "%1s", cmd) == 1) {
        if (cmd[0] == 'c') {
            for (int i = 0; i < DELAY_WORDS; i++) {
                long v;
                if (fscanf(fs, "%ld", &v) != 1) { fprintf(stderr, "short c line\n"); return 1; }
                d.w[i] = (int32_t)v;
            }
        } else if (cmd[0] == 'x') {
            long v;
            int32_t l, r;
            if (fscanf(fs, "%ld", &v) != 1) { fprintf(stderr, "short x line\n"); return 1; }
            dly_fix_run(&d, (int32_t)v, &l, &r);
            fprintf(fo, "%d %d\n", l, r);
            n++;
        } else {
            fprintf(stderr, "bad script command '%s'\n", cmd);
            return 1;
        }
    }
    fclose(fs); fclose(fo);
    printf("delay only: %d samples, d_max %d\n", n, d_max);
    return 0;
}

static int mix_only(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s mix script.txt expected.txt\n", argv[0]);
        return 1;
    }
    int32_t w[MIX_WORDS] = {0};
    FILE *fs = fopen(argv[2], "r"), *fo = fopen(argv[3], "w");
    if (!fs || !fo) { perror("open"); return 1; }
    char cmd[2];
    int n = 0;
    while (fscanf(fs, "%1s", cmd) == 1) {
        if (cmd[0] == 'm') {
            for (int i = 0; i < MIX_WORDS; i++) {
                long v;
                if (fscanf(fs, "%ld", &v) != 1) { fprintf(stderr, "short m line\n"); return 1; }
                w[i] = (int32_t)v;
            }
        } else if (cmd[0] == 'x') {
            long x, wl, wr;
            int32_t l, r;
            if (fscanf(fs, "%ld %ld %ld", &x, &wl, &wr) != 3) { fprintf(stderr, "short x line\n"); return 1; }
            mix_fix_run(w, (int32_t)x, (int32_t)wl, (int32_t)wr, &l, &r);
            fprintf(fo, "%d %d\n", l, r);
            n++;
        } else {
            fprintf(stderr, "bad script command '%s'\n", cmd);
            return 1;
        }
    }
    fclose(fs); fclose(fo);
    printf("mix only: %d samples\n", n);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "chain")) return chain(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "delay")) return delay_only(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "mix")) return mix_only(argc, argv);
    fprintf(stderr, "usage: %s chain|delay|mix ...  (see the header of diffvox_model.c)\n", argv[0]);
    return 1;
}
