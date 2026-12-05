/*
 * specgate.c - a spectral gate used on purpose for its artefacts: bubbles, warble, the
 * "underwater" sound that noise reduction tries so hard to hide.
 *
 * THE IDEA
 *   Chop the audio into overlapping frames, take each frame's spectrum (FFT), keep only a
 *   few strong frequency bins and silence the rest, then go back to audio (inverse FFT) and
 *   stitch the frames together (overlap-add). A bin that flips on and off from frame to
 *   frame plays as a little sine blip at its frequency; hundreds of them flickering at
 *   random is the bubbly/twinkly sound. Every knob below makes that flicker stronger.
 *
 * ONE FRAME, every SG_HOP samples (frame_analyse, bins_warble, frame_synthesise):
 *   1. Window   last SG_N input samples x Hann window (fade in/out, so the edges don't splatter)
 *   2. FFT      -> X[k], k = 0 .. N/2. Bin k is centred on k * 48000 / N Hz
 *   3. Power    P[k] = re^2 + im^2, and the loudest bin Pmax
 *   4. Gate     keep bin k if it is among the keep_bins loudest AND within thresh_db of Pmax
 *               (both swept by an LFO), then drop it anyway with probability `randomness`
 *   5. Tails    a kept bin snaps on instantly. When it's gated off it doesn't stop: it rings
 *               on as a pure sine, its level decaying with time constant release_s, its phase
 *               advanced by exactly what a steady sine at that bin would move in one hop
 *               (2*pi*k*HOP/N), so the tail is a clean tone rather than noise
 *               ...unless bend/wobble are set: then the tail slides off its bin as it
 *               fades (rising/falling/wandering pitch), the "bloop" and gurgle
 *   6. Phase    live bins have their phase pushed towards random (phase_random) or towards 0
 *               (robot). Magnitudes say how loud each bin is; phases say how the bins line up
 *               in time. Scrambling them gives foam, zeroing them gives a buzz
 *   7. IFFT     back to N samples, window again (unless sloppy), add into the output buffer
 *
 * THE FFT
 *   Written out here rather than using CMSIS-DSP so that nothing is hidden. It's the usual
 *   iterative radix-2 FFT, plus the standard trick for real signals: pack the N real samples
 *   into N/2 complex ones (even samples -> real part, odd -> imaginary), do an N/2-point
 *   complex FFT, then untangle the two halves. That halves the work.
 *
 * SPEED
 *   The project builds at -O0, which would make the FFT several times slower. The pragma
 *   below compiles just this file at -O2 (and lets sqrtf become the single VSQRT
 *   instruction). At N = 512 a frame is in the region of 60-100k cycles: around 15-20% of
 *   the 480k cycles available per 2.67 ms interrupt. Every sample in between costs almost
 *   nothing.
 *
 * LATENCY
 *   SG_N samples (512 = 10.7 ms), on top of the 5.3 ms buffer latency in audio.c.
 */
#pragma GCC optimize ("O2", "no-math-errno")

#include "specgate.h"
#include "fx.h"          /* FX_FS */
#include "stm32f4xx.h"   /* DWT cycle counter */
#include <math.h>
#include <string.h>

/* The maximum-warble preset. A starting point: release_s, keep_bins and phase_random do
 * most of the work. */
specgate_params_t sg_warble = {
    .keep_bins    = 12,      /* about 5% of the 257 bins */
    .thresh_db    = 30.0f,
    .lfo_rate_hz  = 0.5f,
    .lfo_depth    = 0.7f,
    .randomness   = 0.35f,
    .release_s    = 0.4f,
    .phase_random = 0.3f,
    .robot        = 0.0f,
    .sloppy       = 0,
    .mix          = 1.0f,
};

/* Bubbles: fewer, purer sine waves that pop in and ring out. Best with SG_N 1024.
 *  - phase_random 0: live bins keep their real phase, so they sound as tones, not hiss
 *  - longer release: every bin that pops on rings out as a sine
 *  - more randomness + a faster LFO: bins keep popping in and out = bubbles
 *  - more keep_bins: at N 1024 there are 513 bins, so 24 is still sparse */
specgate_params_t sg_bubbles = {
    .keep_bins    = 32.0,
    .thresh_db    = 50.0f,
    .lfo_rate_hz  = 0.8f,
    .lfo_depth    = 0.6f,
    .randomness   = 0.7f,
    .release_s    = 0.6f,
    .phase_random = 0.0f,
    .robot        = 0.0f,
    .sloppy       = 0,
    .mix          = 0.6f,
};

/* Burble: short tails that slide and wander in pitch as they fade, layered over the dry
 * voice. Less pure and robotic than sg_bubbles, more "things happening" between notes.
 *  - release 0.2: tails are blips, not tones
 *  - bend + wobble: each blip rises and drifts as it fades = bloop/gurgle transitions
 *  - some phase_random: roughens the onsets so they don't sound like clean sines
 *  - high randomness + fast LFO: constant churn of bins popping in and out
 *  - mix 0.6: the voice stays underneath, the burble rides on top */
specgate_params_t sg_burble = {
    .keep_bins    = 30,
    .thresh_db    = 40.0f,
    .lfo_rate_hz  = 2.5f,
    .lfo_depth    = 0.8f,
    .randomness   = 0.6f,
    .release_s    = 0.2f,
    .bend         = 10.0f,
    .wobble       = 30.0f,
    .phase_random = 0.15f,
    .robot        = 0.0f,
    .sloppy       = 0,
    .mix          = 0.6f,
};

#define N     SG_N
#define H     SG_HOP
#define M     (N / 2)        /* size of the complex FFT */
#define BINS  (M + 1)        /* bins 0 (DC) .. N/2 (Nyquist) */
#define SLIDE_MAX  8.0f      /* furthest a tail may slide off its bin, in bins */

#if (N & (N - 1)) != 0
#error "SG_N must be a power of two"
#endif
#if (N % H) != 0 || (N / H) < 4
#error "SG_HOP must divide SG_N, with SG_N / SG_HOP >= 4"
#endif

/* ============================================================================================
 *  STATE
 * ============================================================================================ */

/* One sine table covers every angle used: window, FFT twiddles, phase steps, random phases.
 * Entry i = sin(2*pi*i/N); cosine is the same table a quarter turn on. */
static float sintab[N];
#define SIN(i)  sintab[(i) & (N - 1)]
#define COS(i)  sintab[((i) + N / 4) & (N - 1)]
#define HANN(n) (0.5f - 0.5f * COS(n))        /* periodic Hann window, n = 0 .. N-1 */

static float inbuf[N];           /* last N input samples; the newest H are filled sample by sample */
static float outbuf[N];          /* overlap-add accumulator; outbuf[0 .. H-1] are finished output */
static float drybuf[N];          /* dry signal delayed by N, to line up with the wet for `mix` */
static int   idx;                /* 0 .. H-1: position within the current hop */
static int   dry_pos;

static float zr[M], zi[M];       /* complex FFT work area */
static float Xr[BINS], Xi[BINS]; /* spectrum of this frame (then overwritten with the output) */
static float P[BINS], sorted[BINS];
static float mag_s[BINS];        /* each bin's current (possibly decaying) output level */
static float phr[BINS], phi[BINS]; /* each bin's current phase, as a unit vector (cos, sin) */
static float slide[BINS];        /* how far each ringing tail has slid off its bin, in bins */

static float ola_scale_win, ola_scale_sloppy;
static float lfo_phase;
static uint32_t rng = 0x2545F491u;
static int   ready;

/* ============================================================================================
 *  SMALL HELPERS
 * ============================================================================================ */

/* xorshift32: a fast, decent pseudo-random generator. */
static inline uint32_t rnd_u32(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static inline float rnd_01(void)                 /* 0 .. 1 */
{
    return (float)(rnd_u32() >> 8) * (1.0f / 16777216.0f);
}

/* Same parabola-sine LFO as fx.c, but stepped once per frame (H samples), not per sample. */
static float lfo_frame(float rate_hz)
{
    lfo_phase += rate_hz * (float)H / FX_FS;
    if (lfo_phase >= 1.0f) lfo_phase -= 1.0f;
    float t = 2.0f * lfo_phase - 1.0f;
    float abs_t = t < 0.0f ? -t : t;
    return 4.0f * t * (1.0f - abs_t);            /* -1 .. +1 */
}

/* The k-th largest value (k = 1 is the max) of a[0 .. n-1]. Quickselect: partitions like
 * quicksort but only follows the side the answer is on. Reorders a[]. */
static float kth_largest(float *a, int n, int k)
{
    int lo = 0, hi = n - 1, target = k - 1;
    while (lo < hi) {
        float pivot = a[(lo + hi) >> 1];
        int i = lo, j = hi;
        while (i <= j) {                         /* big values left, small values right */
            while (a[i] > pivot) i++;
            while (a[j] < pivot) j--;
            if (i <= j) { float t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
        }
        if (target <= j)      hi = j;
        else if (target >= i) lo = i;
        else break;                              /* target sits in the run equal to pivot */
    }
    return a[target];
}

/* ============================================================================================
 *  FFT
 * ============================================================================================ */

/* In-place complex FFT of size M (radix 2, decimation in time). inverse = 1 flips the sign
 * of the twiddles; the 1/M scaling is done by the caller. */
static void cfft(float *re, float *im, int inverse)
{
    /* Bit-reversal reorder: the iterative butterflies need the input in this order. */
    for (int i = 1, j = 0; i < M; i++) {
        int bit = M >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }

    /* Butterflies: combine pairs of 1-point DFTs into 2-point, then 4-point, ... M-point. */
    for (int len = 2; len <= M; len <<= 1) {
        int half = len >> 1;
        int step = N / len;                      /* e^(-j*2*pi*k/len) is table entry k*step */
        for (int i = 0; i < M; i += len) {
            for (int k = 0; k < half; k++) {
                float wr = COS(k * step);
                float wi = inverse ? SIN(k * step) : -SIN(k * step);
                int a = i + k, b = a + half;
                float tr = re[b] * wr - im[b] * wi;
                float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;  im[b] = im[a] - ti;
                re[a] += tr;         im[a] += ti;
            }
        }
    }
}

/* Real FFT of the windowed frame: frame[0 .. N-1] -> Xr/Xi[0 .. N/2].
 * Packing evens/odds as z = x_even + j*x_odd, with Z its M-point FFT:
 *   E[k] = (Z[k] + conj(Z[M-k])) / 2        spectrum of the even samples
 *   O[k] = (Z[k] - conj(Z[M-k])) / 2j       spectrum of the odd samples
 *   X[k] = E[k] + e^(-j*2*pi*k/N) * O[k]    (one stage of FFT butterfly) */
static void rfft_forward(void)
{
    for (int n = 0; n < M; n++) {
        zr[n] = inbuf[2 * n]     * HANN(2 * n);
        zi[n] = inbuf[2 * n + 1] * HANN(2 * n + 1);
    }
    cfft(zr, zi, 0);

    for (int k = 0; k <= M; k++) {
        int k1 = k & (M - 1), k2 = (M - k) & (M - 1);   /* Z is periodic in M */
        float ar = zr[k1], ai = zi[k1];
        float br = zr[k2], bi = -zi[k2];                /* conj(Z[M-k]) */
        float Er = 0.5f * (ar + br), Ei = 0.5f * (ai + bi);
        float Or = 0.5f * (ai - bi), Oi = -0.5f * (ar - br);
        float wr = COS(k), wi = -SIN(k);
        Xr[k] = Er + wr * Or - wi * Oi;
        Xi[k] = Ei + wr * Oi + wi * Or;
    }
}

/* Inverse of the above: Xr/Xi[0 .. N/2] -> zr/zi holding the N real output samples
 * (even samples in zr, odd in zi), already scaled by 1/M. */
static void rfft_inverse(void)
{
    for (int k = 0; k < M; k++) {
        float ar = Xr[k], ai = Xi[k];
        float br = Xr[M - k], bi = -Xi[M - k];          /* conj(X[M-k]) */
        float Er = 0.5f * (ar + br), Ei = 0.5f * (ai + bi);
        float Dr = 0.5f * (ar - br), Di = 0.5f * (ai - bi);
        float wr = COS(k), wi = SIN(k);                 /* O = D * e^(+j*2*pi*k/N) */
        float Or = Dr * wr - Di * wi, Oi = Dr * wi + Di * wr;
        zr[k] = Er - Oi;                                /* Z = E + j*O */
        zi[k] = Ei + Or;
    }
    cfft(zr, zi, 1);
    for (int n = 0; n < M; n++) {
        zr[n] *= 1.0f / M;
        zi[n] *= 1.0f / M;
    }
}

/* ============================================================================================
 *  SET-UP (runs once, on the first sample)
 * ============================================================================================ */

static void specgate_init(void)
{
    for (int i = 0; i < N; i++)
        sintab[i] = sinf(6.2831853f * (float)i / (float)N);

    /* Overlap-add gain. Frames H apart overlap N/H times; summed, the windows give a constant
     * (that's why Hann is used), but not 1. Measure it and divide it out. */
    float sum_win = 0.0f, sum_sloppy = 0.0f;
    for (int n = 0; n < H; n++)
        for (int j = n; j < N; j += H) {
            sum_win    += HANN(j) * HANN(j);            /* analysis x synthesis window */
            sum_sloppy += HANN(j);                      /* analysis window only */
        }
    ola_scale_win    = (float)H / sum_win;
    ola_scale_sloppy = (float)H / sum_sloppy;

    for (int k = 0; k < BINS; k++) { phr[k] = 1.0f; phi[k] = 0.0f; }
    ready = 1;
}

/* ============================================================================================
 *  ONE FRAME: analysis and synthesis, shared by both gates
 * ============================================================================================ */

/* 1-2. Window + FFT of the last N inputs, then slide the input along by one hop. */
static void frame_analyse(void)
{
    rfft_forward();
    memmove(inbuf, inbuf + H, (N - H) * sizeof(float));
}

/* 7. Back to samples, window again (or not), overlap-add. */
static void frame_synthesise(int sloppy)
{
    rfft_inverse();

    memmove(outbuf, outbuf + H, (N - H) * sizeof(float));   /* the first H have been played */
    memset(outbuf + N - H, 0, H * sizeof(float));

    if (sloppy) {
        for (int n = 0; n < M; n++) {
            outbuf[2 * n]     += zr[n] * ola_scale_sloppy;
            outbuf[2 * n + 1] += zi[n] * ola_scale_sloppy;
        }
    } else {
        for (int n = 0; n < M; n++) {
            outbuf[2 * n]     += zr[n] * HANN(2 * n)     * ola_scale_win;
            outbuf[2 * n + 1] += zi[n] * HANN(2 * n + 1) * ola_scale_win;
        }
    }
}

/* ============================================================================================
 *  BIN PROCESSING 1: the warble gate (fx_specgate)
 * ============================================================================================ */

static void bins_warble(const specgate_params_t *p)
{
    /* 3. Power per bin, and the loudest. */
    float pmax = 0.0f;
    for (int k = 0; k < BINS; k++) {
        P[k] = Xr[k] * Xr[k] + Xi[k] * Xi[k];
        if (P[k] > pmax) pmax = P[k];
    }

    /* 4. Gate threshold: the stricter of "within thresh_db of the loudest" and "among the K
     *    loudest". The LFO stretches both together: more bins, then fewer, then more. */
    float l = lfo_frame(p->lfo_rate_hz) * p->lfo_depth;   /* -depth .. +depth */
    float thr_db = p->thresh_db * (1.0f + l);
    if (thr_db < 0.0f) thr_db = 0.0f;
    float pth = pmax * powf(10.0f, -thr_db / 10.0f);

    if (p->keep_bins > 0) {
        int k_eff = (int)((float)p->keep_bins * (1.0f + l) + 0.5f);
        if (k_eff < 1)    k_eff = 1;
        if (k_eff < BINS) {
            memcpy(sorted, P, sizeof(P));
            float pk = kth_largest(sorted, BINS, k_eff);
            if (pk > pth) pth = pk;
        }
    }

    /* 5. Tails: per-hop level decay, exp(-hop time / release time). */
    float decay = (p->release_s > 0.0f) ? expf(-(float)H / (p->release_s * FX_FS)) : 0.0f;
    const float hop_s = (float)H / FX_FS;       /* time between frames, for bend/wobble */

    for (int k = 0; k < BINS; k++) {
        int on = P[k] >= pth && P[k] > 1e-20f && rnd_01() >= p->randomness;
        float mag  = on ? sqrtf(P[k]) : 0.0f;
        float held = mag_s[k] * decay;

        if (on && mag >= held) {
            /* Live bin: take its level and phase from this frame... */
            float inv = 1.0f / mag;
            float cr = Xr[k] * inv, ci = Xi[k] * inv;

            /* 6. ...then smear the phase towards random and/or towards zero. */
            if (p->phase_random > 0.0f) {
                uint32_t r = rnd_u32();
                cr += (COS(r) - cr) * p->phase_random;
                ci += (SIN(r) - ci) * p->phase_random;
            }
            if (p->robot > 0.0f) {
                cr += (1.0f - cr) * p->robot;
                ci += (0.0f - ci) * p->robot;
            }
            mag_s[k] = mag;
            phr[k] = cr;
            phi[k] = ci;
            slide[k] = 0.0f;                     /* a fresh note starts on its own bin */
        } else {
            /* Gated off (or quieter than its own tail): keep ringing. Rotate the phase by
             * what a steady sine at bin k turns through in one hop, 2*pi*k*H/N. */
            mag_s[k] = held;

            /* bend/wobble: let the tail drift off its bin. Turning the phase faster or slower
             * than 2*pi*k*H/N per hop plays it sharper or flatter: (k + slide) bins instead
             * of k. Small slides are clean glides; past a bin or two the overlapping frames
             * stop agreeing and it turns into a gurgling flutter, which is also wanted here. */
            slide[k] += (p->bend + p->wobble * (rnd_01() - 0.5f) * 2.0f) * hop_s;
            if (slide[k] >  SLIDE_MAX) slide[k] =  SLIDE_MAX;
            if (slide[k] < -SLIDE_MAX) slide[k] = -SLIDE_MAX;

            /* Table index for the angle 2*pi*(k + slide)*H/N. Each table step is 1/H of a bin,
             * fine enough for smooth glides. The & in COS/SIN wraps negatives correctly. */
            int ri = (int)(((float)k + slide[k]) * (float)H + 0.5f);
            float rr = COS(ri), rim = SIN(ri);
            float t = phr[k] * rr - phi[k] * rim;
            phi[k]  = phr[k] * rim + phi[k] * rr;
            phr[k]  = t;
        }

        Xr[k] = mag_s[k] * phr[k];
        Xi[k] = mag_s[k] * phi[k];
    }
    Xi[0] = 0.0f;                                /* DC and Nyquist bins of a real signal */
    Xi[M] = 0.0f;                                /* have no imaginary part */
}

/* ============================================================================================
 *  BIN PROCESSING 2: the simple 3-knob gate (fx_specgate_simple)
 * ============================================================================================
 *
 *  A port of the bin logic in Andrew Reeman's Spectral Gate (SpectralSuite,
 *  github.com/andrewreeman/SpectralSuite, Unlicense): SpectralGateFFTProcessor.cpp.
 *
 *  His magnitudes are normalised by 2/N after a Hann window, so a full-scale sine sitting
 *  in one bin reads about 0.5. Ours are unnormalised, hence the * 2/N below; with that his
 *  thresholds mean the same thing here. From the three knobs (all 0 .. 1) he derives:
 *      gate_high = cutoff^10          strong if magnitude >= this
 *      gate_low  = 0.6 * cutoff       weak if magnitude < this
 *      strong bins scaled by balance^3, weak bins by (1 - balance)^4,
 *      anything in between silenced.
 *  For cutoff below about 0.94, gate_high is lower than gate_low, so the "in between" band
 *  is empty and it's simply: above cutoff^10 = strong, below = weak. (At cutoff 0.6:
 *  threshold 0.006, about -44 dB below a full-scale sine.) Above about 0.94 a band of
 *  middling bins gets cut out entirely, which is where it gets most holey.
 *    balance 0.7 : strong bins at about unity, weak ones 42 dB down (his default)
 *    balance 1   : strong bins +9.5 dB, weak removed -> classic gate, sparse/bubbly
 *    balance 0   : strong removed, weak kept (+9.5 dB) -> inverse gate, only the quiet fizz
 *    balance 0.5 : strong -8 dB, weak -15 dB: the gap between them is small
 *  Tilt slides the threshold with frequency: tilt 1 needs highs to be louder to pass
 *  (darker), tilt 0 needs lows to be louder (thinner). 0.5 = flat. His plugin also has a
 *  tilt on/off switch; tilt 0.5 is the same as off.
 *  He passes the phase through untouched, and drops the DC bin. So does this.
 */
/* His plugin's overall gain. His forward FFT is scaled by 2/N and his inverse not at all
 * (x2 overall), and his Hann x Hann overlap-add at 4 overlaps sums to 1.5 without being
 * divided out: x3, +9.5 dB. Our engine is exactly x1, so this puts it back. It's why his
 * default balance is 0.7: 0.7^3 x 3 = 1.03, so strong bins come out at about unity.
 * At balance 1 strong bins are +9.5 dB: turn the input down if it clips. */
#define HIS_GAIN  3.0f

static void bins_simple(float cutoff, float balance, float tilt)
{
    if (cutoff  < 0.0f) cutoff  = 0.0f;
    if (cutoff  > 1.0f) cutoff  = 1.0f;
    if (balance < 0.0f) balance = 0.0f;
    if (balance > 1.0f) balance = 1.0f;

    const float gate_high = powf(cutoff, 10.0f);
    const float gate_low  = cutoff * 0.6f;
    const float strong    = balance * balance * balance * HIS_GAIN;
    const float wb        = 1.0f - balance;
    const float weak      = wb * wb * wb * wb * HIS_GAIN;
    const float t         = (tilt - 0.5f) * 2.0f;       /* -1 .. +1, 0 = flat */
    const float norm      = 2.0f / (float)N;            /* to his magnitude scale */

    for (int k = 1; k < M; k++) {
        float frac = (float)k / (float)M;               /* 0 at DC .. 1 at Nyquist */
        float off  = (frac - 0.5f) * 2.0f * gate_high * t;
        float gh   = gate_high + off;
        float gl   = gate_low + off * 0.8f;

        float mag = sqrtf(Xr[k] * Xr[k] + Xi[k] * Xi[k]) * norm;
        float g   = (mag >= gh) ? strong : (mag < gl) ? weak : 0.0f;
        Xr[k] *= g;
        Xi[k] *= g;
    }
    Xr[0] = Xi[0] = 0.0f;                               /* DC dropped, as in his */
    Xr[M] = Xi[M] = 0.0f;                               /* he never processes Nyquist either */
}

/* ============================================================================================
 *  PUBLIC: one sample in, one sample out
 * ============================================================================================ */

/* CPU cost of the last / worst frame, in CPU cycles (180 per microsecond). Watch these in Live
 * Expressions to choose SG_N: the budget is 480,000 cycles per 2.67 ms interrupt, shared with
 * everything else in audio_process(). */
volatile uint32_t sg_frame_cycles, sg_frame_cycles_max;

static void cycle_counter_start(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;     /* enable the DWT block */
    DWT->CYCCNT = 0;
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;               /* free-running CPU cycle counter */
}

/* The part both gates share: collect input, play out finished output, keep the dry copy.
 * Returns 1 when a full hop has been collected and a frame is due. */
static int push_sample(float x, float *wet, float *dry)
{
    if (!ready) { specgate_init(); cycle_counter_start(); }

    inbuf[N - H + idx] = x;                      /* collect this hop's input */
    *wet = outbuf[idx];                          /* play out the finished part */

    *dry = drybuf[dry_pos];                      /* dry, delayed by N to line up with wet */
    drybuf[dry_pos] = x;
    dry_pos = (dry_pos + 1) & (N - 1);

    if (++idx == H) { idx = 0; return 1; }
    return 0;
}

static inline void frame_done(uint32_t t0)
{
    sg_frame_cycles = DWT->CYCCNT - t0;
    if (sg_frame_cycles > sg_frame_cycles_max) sg_frame_cycles_max = sg_frame_cycles;
}

float fx_specgate(float x, const specgate_params_t *p)
{
    float wet, dry;
    if (push_sample(x, &wet, &dry)) {            /* a full hop collected: run one frame */
        uint32_t t0 = DWT->CYCCNT;
        frame_analyse();
        bins_warble(p);
        frame_synthesise(p->sloppy);
        frame_done(t0);
    }
    return dry + (wet - dry) * p->mix;
}

float fx_specgate_simple(float x, float cutoff, float balance, float tilt)
{
    float wet, dry;
    if (push_sample(x, &wet, &dry)) {
        uint32_t t0 = DWT->CYCCNT;
        frame_analyse();
        bins_simple(cutoff, balance, tilt);
        frame_synthesise(0);
        frame_done(t0);
    }
    (void)dry;
    return wet;
}
