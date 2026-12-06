#include "dvx_bench.h"
#include "dvx.h"
#include "dvx_default_preset.h"
#include <math.h>
#include <stdio.h>

#define BENCH_SAMPLES 88200   /* 2 s at 44.1 kHz */
#define BENCH_BLOCK   32

static dvx_t s_dvx;           /* ~113 KB: must be static, never on the stack */

/* Deterministic generator: sawtooth "voice" + syllable envelope + LCG noise. */
typedef struct { float ph, env_ph; uint32_t lcg; uint32_t n; } gen_t;

static float gen_next(gen_t *g)
{
    g->ph += 180.0f / 44100.0f;      if (g->ph >= 1.0f) g->ph -= 1.0f;
    g->env_ph += 1.7f / 44100.0f;    if (g->env_ph >= 1.0f) g->env_ph -= 1.0f;
    float env = 1.0f - fabsf(2.0f * g->env_ph - 1.0f);           /* triangle 0..1 */
    g->lcg = g->lcg * 1664525u + 1013904223u;
    float noise = (float)(int32_t)g->lcg * (1.0f / 2147483648.0f);
    float x = 0.25f * env * (2.0f * g->ph - 1.0f) + (env > 0.2f ? 0.03f * noise : 0.0f);
    if (g->n++ > (BENCH_SAMPLES * 7u) / 10u) x *= 0.05f;          /* quiet tail */
    return x;
}

int dvx_bench_run(dvx_print_fn print, dvx_cycles_fn cycles, uint32_t cpu_hz, uint32_t fs_budget)
{
    char line[160];
    float in[BENCH_BLOCK], l[BENCH_BLOCK], r[BENCH_BLOCK];
    gen_t g = {0.0f, 0.0f, 12345u, 0u};
    double el = 0.0, er = 0.0;
    float peak = 0.0f;
    uint32_t cmin = 0xFFFFFFFFu, cmax = 0u;
    uint64_t csum = 0u;
    int blocks = 0;

    dvx_init(&s_dvx);
    dvx_set_coefs(&s_dvx, &dvx_default_preset, 1);

    snprintf(line, sizeof line, "dvx bench: state %u bytes, coefs %u bytes, latency %ld samples",
             (unsigned)sizeof(dvx_t), (unsigned)sizeof(dvx_coefs_t), (long)s_dvx.la_n);
    print(line);

    for (int i = 0; i < BENCH_SAMPLES; i += BENCH_BLOCK) {
        for (int j = 0; j < BENCH_BLOCK; j++) in[j] = gen_next(&g);
        uint32_t c0 = cycles ? cycles() : 0u;
        dvx_process(&s_dvx, in, l, r, BENCH_BLOCK);
        if (cycles) {
            uint32_t dc = cycles() - c0;
            if (dc < cmin) cmin = dc;
            if (dc > cmax) cmax = dc;
            csum += dc;
        }
        for (int j = 0; j < BENCH_BLOCK; j++) {
            el += (double)l[j] * l[j];
            er += (double)r[j] * r[j];
            float a = fabsf(l[j]) > fabsf(r[j]) ? fabsf(l[j]) : fabsf(r[j]);
            if (a > peak) peak = a;
        }
        blocks++;
    }
    int n = blocks * BENCH_BLOCK;
    double rl = sqrt(el / n), rr = sqrt(er / n);
    snprintf(line, sizeof line, "checksum: rmsL=%.6f rmsR=%.6f peak=%.6f", rl, rr, (double)peak);
    print(line);

    if (cycles && cpu_hz && fs_budget) {
        double avg = (double)csum / blocks;
        double budget = (double)cpu_hz / fs_budget * BENCH_BLOCK;
        snprintf(line, sizeof line, "cpu %lu MHz, block %d samples", (unsigned long)(cpu_hz / 1000000u), BENCH_BLOCK);
        print(line);
        snprintf(line, sizeof line,
                 "cycles/block(%d): min=%lu avg=%.0f max=%lu  budget@%luHz=%.0f  load avg=%.1f%% max=%.1f%%",
                 BENCH_BLOCK, (unsigned long)cmin, avg, (unsigned long)cmax, (unsigned long)fs_budget,
                 budget, 100.0 * avg / budget, 100.0 * cmax / budget);
        print(line);
    }
    int ok = isfinite(rl) && isfinite(rr) && rl > 1e-4 && peak < 4.0f;
    print(ok ? "RESULT: PASS" : "RESULT: FAIL");
    return ok ? 0 : 1;
}
