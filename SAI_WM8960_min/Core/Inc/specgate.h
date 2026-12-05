#ifndef SPECGATE_H
#define SPECGATE_H

/* Spectral gate tuned for artefacts: watery, bubbly, warbly. See specgate.c.
 *
 *   x = fx_specgate(x, &sg_warble);     in audio_process(), like any fx_ effect
 *
 * One sample in, one out, delayed by SG_N samples (10.7 ms at N = 512). Like the fx_
 * effects it keeps its memory in statics, so use it only once in the chain. */

#include <stdint.h>

/* FFT size and hop, fixed at compile time. N must be a power of two; HOP must divide N.
 *   N 512  : 94 Hz bins, choppier, ~20 KB RAM. Fits alongside the 75 KB echo.
 *   N 1024 : 47 Hz bins, smearier and more liquid, ~40 KB: shrink ECHO_MAX_SAMPLES in fx.c.
 * HOP 128 matches the DMA half-buffer, so one FFT frame runs per audio interrupt.
 * N / HOP must be at least 4 for clean overlap-add (it is 4 at the defaults). */
#ifndef SG_N
#define SG_N    512
#endif
#ifndef SG_HOP
#define SG_HOP  128
#endif

typedef struct {
    /* --- Which bins survive each frame (the "how thin" knobs) --- */
    int   keep_bins;     /* keep only the K loudest bins. Fewer = sparser, more bubbly. 0 = no limit */
    float thresh_db;     /* ...and only bins within this many dB of the loudest. Smaller = sparser */

    /* --- Movement --- */
    float lfo_rate_hz;   /* slow sweep of keep_bins and thresh_db: bubbles surging */
    float lfo_depth;     /* 0 .. 1: how far the sweep goes (1 = from nothing to double) */
    float randomness;    /* 0 .. 1: chance each surviving bin is dropped anyway: sparkle */

    /* --- Tails --- */
    float release_s;     /* how long a bin rings on as a sine after it's gated off. 0 = dry chop,
                            0.2 - 1 = liquid, 3+ = near freeze */
    float bend;          /* bins/second a ringing tail slides in pitch as it fades. + = rising
                            "bloop" (water drop), - = falling. One bin = fs/N Hz. 0 = steady tone */
    float wobble;        /* random drift of each tail's pitch, bins/second: burble, gurgle. 0 = none */

    /* --- Phase (the "texture" knobs) --- */
    float phase_random;  /* 0 .. 1: blend each live bin towards a random phase: foamy, breathy */
    float robot;         /* 0 .. 1: blend towards zero phase: buzz at fs / HOP (375 Hz) */

    /* --- Reconstruction --- */
    int   sloppy;        /* 1 = skip the output window: frame edges click at fs / HOP: flutter */
    float mix;           /* 0 = dry only, 1 = wet only */
} specgate_params_t;

/* The maximum-warble preset. It isn't const, so you can change fields while it runs, e.g. from
 * the debugger's Live Expressions view or from main. */
extern specgate_params_t sg_warble;
extern specgate_params_t sg_bubbles;   /* purer sine bubbles; best with SG_N 1024 */
extern specgate_params_t sg_burble;    /* short sliding tails over the dry voice: burbly, less robotic */

float fx_specgate(float x, const specgate_params_t *p);

/* The simple 3-knob gate, after Andrew Reeman's Spectral Gate (SpectralSuite). Same FFT
 * engine and latency, and it shares its memory with fx_specgate: use one or the other.
 *   cutoff  0 .. 1  magnitude threshold (his default 0.6). Higher = fewer bins pass
 *   balance 0 .. 1  weak vs strong: 1 = only strong bins, 0 = only weak (his default 0.7)
 *   tilt    0 .. 1  threshold slope across frequency, 0.5 = flat (his default)
 * His plugin runs at N 2048, hop 512 (SG_N / SG_HOP) by default. */
float fx_specgate_simple(float x, float cutoff, float balance, float tilt);

/* Cycles taken by the last and the worst FFT frame (budget: 480,000 per interrupt). */
extern volatile uint32_t sg_frame_cycles, sg_frame_cycles_max;

#endif /* SPECGATE_H */
