/*
 * dvx.c - DiffVox real-time chain. Portable C99, float32.
 * Hot loops are written so CMSIS-DSP drop-ins are straightforward
 * (arm_biquad_cascade_df2T_f32, arm_fir_f32, arm_mat_vec_mult_f32).
 */
#include "dvx.h"
#include <math.h>
#include <string.h>

static const int32_t k_fdn_len[DVX_FDN_N] = {
    DVX_FDN_D0, DVX_FDN_D1, DVX_FDN_D2, DVX_FDN_D3, DVX_FDN_D4, DVX_FDN_D5};

#define HIST (DVX_FDN_TAPS - 1)
#define LA_MASK (DVX_LA_RING - 1)
#if (DVX_LA_RING & LA_MASK) != 0
#error "DVX_LA_RING must be a power of two"
#endif

/* ------------------------------------------------------------ helpers -- */
static inline float bq_tick(const dvx_bq_t *c, float *z, float x)
{
    float y = c->b0 * x + z[0];
    z[0] = c->b1 * x - c->a1 * y + z[1];
    z[1] = c->b2 * x - c->a2 * y;
    return y;
}

#if DVX_DELAY_Q15 || DVX_FDN_Q15
static inline int16_t q15_put(float v)
{
    float s = v * DVX_DELAY_Q15_SCALE;
    if (s > 32767.0f) s = 32767.0f;
    if (s < -32768.0f) s = -32768.0f;
    return (int16_t)lrintf(s);
}
#endif

#if DVX_DELAY_Q15
#define DPUT(v) q15_put(v)
#define DGET(v) ((float)(v) * (1.0f / DVX_DELAY_Q15_SCALE))
#else
#define DPUT(v) (v)
#define DGET(v) (v)
#endif
#if DVX_FDN_Q15
#define FPUT(v) q15_put(v)
#define FGET(v) ((float)(v) * (1.0f / DVX_DELAY_Q15_SCALE))
#else
#define FPUT(v) (v)
#define FGET(v) (v)
#endif

/* 20*log10(sqrt(e)) = 10*log10(e);  10^(x/20) = exp(x * ln10/20)
 * TODO(perf): replace with fast log2/exp2 approximations on the M4. */
static inline float pow_db_to_amp(float db) { return expf(db * 0.11512925465f); }
static inline float ms_to_db(float e) { return 10.0f * log10f(e); }

/* ------------------------------------------------------------ public --- */
uint32_t dvx_crc32(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    while (len--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

void dvx_init(dvx_t *s)
{
    memset(s, 0, sizeof(*s));
    s->g = s->g_prev = 1.0f;     /* torchcomp starts the smoother at unity */
    s->dly_n = 1;
}

void dvx_set_coefs(dvx_t *s, const dvx_coefs_t *k, int reset_tails)
{
    s->k = *k;
    s->clamped = 0;

    float la = k->comp.la_samples;
    int32_t n = (int32_t)ceilf(la);
    if (n > DVX_LA_RING - 1) { n = DVX_LA_RING - 1; la = (float)n; s->clamped |= 2u; }
    if (n < 0) { n = 0; la = 0.0f; }
    s->la_n = n;
    s->la_frac = (float)n - la;

    int32_t dn = k->delay.n;
    if (dn > DVX_DELAY_MAX) { dn = DVX_DELAY_MAX; s->clamped |= 1u; }
    if (dn < 1) dn = 1;
    if (dn != s->dly_n || reset_tails) {
        memset(s->dly, 0, sizeof(s->dly));
        memset(s->dly_z, 0, sizeof(s->dly_z));
        s->dly_rp = 0;
        s->dly_n = dn;
    }
    if (reset_tails) {
        memset(s->fdn_line, 0, sizeof(s->fdn_line));
        memset(s->fdn_hist, 0, sizeof(s->fdn_hist));
        memset(s->fdn_rp, 0, sizeof(s->fdn_rp));
        memset(s->rev_z, 0, sizeof(s->rev_z));
    }
}

int dvx_load_blob(dvx_t *s, const void *blob, uint32_t len)
{
    if (len < sizeof(dvx_blob_t)) return -1;
    const dvx_blob_t *b = (const dvx_blob_t *)blob;
    if (b->magic != DVX_BLOB_MAGIC || b->version != DVX_BLOB_VERSION) return -2;
    if (b->size != sizeof(dvx_coefs_t)) return -3;
    if (dvx_crc32(&b->coefs, sizeof(dvx_coefs_t)) != b->crc32) return -4;
    dvx_set_coefs(s, &b->coefs, 0);
    return 0;
}

/* ------------------------------------------------------------ process -- */
void dvx_process(dvx_t *s, const float *in, float *out_l, float *out_r, int n)
{
    const dvx_coefs_t *k = &s->k;
    float h[DVX_MAX_BLOCK];          /* post-dynamics mono            */
    float dl[DVX_MAX_BLOCK], dr[DVX_MAX_BLOCK];   /* delay out         */
    float s_fir[DVX_FDN_N][DVX_MAX_BLOCK];

    if (n > DVX_MAX_BLOCK) n = DVX_MAX_BLOCK;

    /* 1. PEQ cascade + compressor/expander + lookahead ------------------- */
    const dvx_comp_t *cp = &k->comp;
    for (int t = 0; t < n; t++) {
        float x = in[t];
        for (int i = 0; i < DVX_N_PEQ; i++) x = bq_tick(&k->peq[i], s->peq_z[i], x);

        float x2 = x * x;
        if (x2 < 1e-8f) x2 = 1e-8f;
        s->rms_e += cp->avg_coef * (x2 - s->rms_e);
        float L = ms_to_db(s->rms_e);
        float gc = cp->cmp_slope * (cp->cmp_th - L);
        float ge = cp->exp_slope * (cp->exp_th - L);
        float gdb = gc < ge ? gc : ge;
        if (gdb > 0.0f) gdb = 0.0f;
        float f = pow_db_to_amp(gdb);
        float kc = (f < s->g) ? cp->at : cp->rt;
        s->g_prev = s->g;
        s->g += kc * (f - s->g);

        /* lookahead: delay audio by la_n, read gain at fractional offset */
        s->la_buf[s->la_w & LA_MASK] = x;
        float xd = s->la_buf[(s->la_w - (uint32_t)s->la_n) & LA_MASK];
        s->la_w++;
        float gi = s->g + s->la_frac * (s->g_prev - s->g);
        h[t] = xd * gi * cp->make_up;
    }

    /* 2. ping-pong delay ------------------------------------------------- */
    {
        const dvx_delay_t *d = &k->delay;
        int32_t rp = s->dly_rp, len = s->dly_n;
        for (int t = 0; t < n; t++) {
            float y0 = DGET(s->dly[0][rp]);
            float y1 = DGET(s->dly[1][rp]);
            float s0 = bq_tick(&d->fb, s->dly_z[0], y0);
            float s1 = bq_tick(&d->fb, s->dly_z[1], y1);
            s->dly[0][rp] = DPUT(s1 + h[t]);
            s->dly[1][rp] = DPUT(s0);
            if (++rp >= len) rp = 0;
            y0 *= d->gain; y1 *= d->gain;
            dl[t] = d->odd_pan[0] * y0 + d->even_pan[0] * y1;
            dr[t] = d->odd_pan[1] * y0 + d->even_pan[1] * y1;
        }
        s->dly_rp = rp;
    }

    /* 3. FDN: read line outputs for the whole block (valid: n <= min len),
     *    run absorption FIRs, then feedback through U ------------------ */
    dvx_fsamp_t *line = s->fdn_line;
    for (int i = 0; i < DVX_FDN_N; i++) {
        const int32_t len = k_fdn_len[i];
        int32_t rp = s->fdn_rp[i];
        float *hist = s->fdn_hist[i];
        for (int t = 0; t < n; t++) {
            int32_t idx = rp + t;
            if (idx >= len) idx -= len;
            hist[HIST + t] = FGET(line[idx]);
        }
        /* s_i[t] = sum_j fir[j] * y[t-j]   (symmetric FIR: CMSIS order-agnostic) */
        const float *c = k->fdn.fir[i];
        for (int t = 0; t < n; t++) {
            const float *yp = &hist[HIST + t];
            float acc = 0.0f;
            for (int j = 0; j < DVX_FDN_TAPS; j++) acc += c[j] * yp[-j];
            s_fir[i][t] = acc;
        }
        line += len;
    }

    float rl[DVX_MAX_BLOCK], rr[DVX_MAX_BLOCK];
    for (int t = 0; t < n; t++) {
        float in_l = h[t] + k->send * dl[t];
        float in_r = h[t] + k->send * dr[t];
        float sv[DVX_FDN_N], fb[DVX_FDN_N];
        float yl = 0.0f, yr = 0.0f;
        for (int i = 0; i < DVX_FDN_N; i++) {
            sv[i] = s_fir[i][t];
            float y = s->fdn_hist[i][HIST + t];
            yl += k->fdn.c[0][i] * y;
            yr += k->fdn.c[1][i] * y;
        }
        for (int i = 0; i < DVX_FDN_N; i++) {
            float a = k->fdn.b[i][0] * in_l + k->fdn.b[i][1] * in_r;
            for (int j = 0; j < DVX_FDN_N; j++) a += k->fdn.U[i][j] * sv[j];
            fb[i] = a;
        }
        line = s->fdn_line;
        for (int i = 0; i < DVX_FDN_N; i++) {
            int32_t idx = s->fdn_rp[i] + t;
            if (idx >= k_fdn_len[i]) idx -= k_fdn_len[i];
            line[idx] = FPUT(fb[i]);
            line += k_fdn_len[i];
        }
        rl[t] = yl; rr[t] = yr;
    }
    for (int i = 0; i < DVX_FDN_N; i++) {
        int32_t rp = s->fdn_rp[i] + n;
        if (rp >= k_fdn_len[i]) rp -= k_fdn_len[i];
        s->fdn_rp[i] = rp;
        memmove(s->fdn_hist[i], &s->fdn_hist[i][n], HIST * sizeof(float));
    }

    /* 4. reverb EQ, mix -------------------------------------------------- */
    for (int t = 0; t < n; t++) {
        float a = rl[t], b = rr[t];
        for (int i = 0; i < DVX_N_REVEQ; i++) {
            a = bq_tick(&k->rev_eq[i], s->rev_z[0][i], a);
            b = bq_tick(&k->rev_eq[i], s->rev_z[1][i], b);
        }
        out_l[t] = k->pan[0] * h[t] + dl[t] + a;
        out_r[t] = k->pan[1] * h[t] + dr[t] + b;
    }
}
