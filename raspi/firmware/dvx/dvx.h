/*
 * dvx.h - DiffVox vocal effects chain, real-time renderer.
 *
 *   mono in -> PEQ x6 -> compressor/expander (lookahead) -+-> pan ---------------+-> L/R out
 *                                                          +-> ping-pong delay ---+
 *                                                          |        | send        |
 *                                                          +-------(+)-> FDN -> EQ+
 *
 * Port of modules/rt.py + presets/rt_config.yaml (SonyResearch/diffvox).
 * The renderer consumes a pre-designed coefficient bank (dvx_coefs_t); turning
 * the 130 model parameters into that bank is done by tools/export_coefs.py on a
 * host today and will move on-device (dvx_design.c) in a later phase.
 *
 * Input level matters: presets were fitted on vocals normalised to -18 LUFS.
 */
#ifndef DVX_H
#define DVX_H

#include <stdint.h>
#include "dvx_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* y = b0 x + b1 x1 + b2 x2 - a1 y1 - a2 y2   (a0 normalised to 1) */
typedef struct { float b0, b1, b2, a1, a2; } dvx_bq_t;

typedef struct {
    float avg_coef;      /* RMS detector one-pole coefficient            */
    float at, rt;        /* gain smoothing coefficients (attack/release) */
    float cmp_th, exp_th;/* thresholds, dB                               */
    float cmp_slope;     /* 1 - 1/cmp_ratio  (>= 0)                      */
    float exp_slope;     /* 1 - 1/exp_ratio  (<  0)                      */
    float make_up;       /* linear make-up gain                          */
    float la_samples;    /* lookahead, fractional samples                */
} dvx_comp_t;

typedef struct {
    int32_t  n;          /* delay length in samples                      */
    dvx_bq_t fb;         /* low-pass in the feedback path, b* x feedback */
    float    gain;
    float    odd_pan[2], even_pan[2];
} dvx_delay_t;

typedef struct {
    float b[DVX_FDN_N][2];
    float c[2][DVX_FDN_N];
    float U[DVX_FDN_N][DVX_FDN_N];
    float fir[DVX_FDN_N][DVX_FDN_TAPS];   /* linear-phase absorption filters */
} dvx_fdn_t;

/* Complete coefficient bank. Binary blob layout = this struct, little-endian. */
typedef struct {
    dvx_bq_t    peq[DVX_N_PEQ];
    dvx_comp_t  comp;
    float       send;            /* delay -> reverb send                   */
    float       pan[2];          /* direct path L/R gains                  */
    dvx_delay_t delay;
    dvx_fdn_t   fdn;
    dvx_bq_t    rev_eq[DVX_N_REVEQ];
} dvx_coefs_t;

#define DVX_BLOB_MAGIC   0x31585644u   /* "DVX1" */
#define DVX_BLOB_VERSION 1u
typedef struct {
    uint32_t magic, version, size, crc32;  /* crc32 over coefs              */
    dvx_coefs_t coefs;
} dvx_blob_t;

#if DVX_DELAY_Q15
typedef int16_t dvx_dsamp_t;
#else
typedef float dvx_dsamp_t;
#endif
#if DVX_FDN_Q15
typedef int16_t dvx_fsamp_t;
#else
typedef float dvx_fsamp_t;
#endif

/* FDN line lengths after centring the 97-tap FIR (997..2099 minus 48). */
#define DVX_FDN_D0 949
#define DVX_FDN_D1 1105
#define DVX_FDN_D2 1279
#define DVX_FDN_D3 1511
#define DVX_FDN_D4 1753
#define DVX_FDN_D5 2051
#define DVX_FDN_DSUM (DVX_FDN_D0 + DVX_FDN_D1 + DVX_FDN_D2 + DVX_FDN_D3 + DVX_FDN_D4 + DVX_FDN_D5)

typedef struct {
    dvx_coefs_t k;

    /* main path */
    float peq_z[DVX_N_PEQ][2];
    float rms_e;                 /* detector state (mean square)   */
    float g, g_prev;             /* smoothed gain and previous     */
    float la_buf[DVX_LA_RING];
    uint32_t la_w;
    int32_t  la_n;               /* integer part of lookahead      */
    float    la_frac;

    /* ping-pong delay */
    dvx_dsamp_t dly[2][DVX_DELAY_MAX];
    int32_t dly_n, dly_rp;
    float   dly_z[2][2];

    /* FDN */
    dvx_fsamp_t fdn_line[DVX_FDN_DSUM];
    int32_t fdn_rp[DVX_FDN_N];
    float   fdn_hist[DVX_FDN_N][DVX_FDN_TAPS - 1 + DVX_MAX_BLOCK];
    float   rev_z[2][DVX_N_REVEQ][2];

    uint32_t clamped;            /* bit0: delay clamped, bit1: lookahead clamped */
} dvx_t;

void dvx_init(dvx_t *s);
/* Apply a new coefficient bank. Safe between blocks. Clears delay/FDN state
 * only when reset_tails != 0 (needed if delay length changed a lot). */
void dvx_set_coefs(dvx_t *s, const dvx_coefs_t *k, int reset_tails);
/* Validate and apply a serialised blob. Returns 0 on success. */
int  dvx_load_blob(dvx_t *s, const void *blob, uint32_t len);
/* in: mono, n <= DVX_MAX_BLOCK. out_l / out_r: stereo. Latency = la_n samples. */
void dvx_process(dvx_t *s, const float *in, float *out_l, float *out_r, int n);

uint32_t dvx_crc32(const void *data, uint32_t len);

#ifdef __cplusplus
}
#endif
#endif /* DVX_H */
