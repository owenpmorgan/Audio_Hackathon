/*
 * fx.c - basic audio effects, one function per effect.
 *
 * Ported to plain C from the examples in Klang (https://github.com/nashaudio/klang,
 * Klang Open License 1.0, (c) nash.audio): Gain/Tremolo, Distortion/Shaping,
 * Filtering/WahWah, Delay/Echo, Modulation/Chorus.
 *
 * HOW TO USE
 *   Each function takes one sample and returns one sample, so effects are chained by
 *   feeding one's output into the next, in audio_process() (audio.c):
 *       x = fx_softclip(x, 3.0f);
 *       x = fx_echo(x, 0.3f, 0.4f);
 *   Order matters, just like pedals: distortion into echo is not echo into distortion.
 *
 * THINGS TO KNOW
 *   - Samples are float, full scale = -1.0 .. +1.0. audio.c converts the 24-bit integers
 *     from the SAI to float before the chain, and back (with clipping) after it.
 *   - Effects with memory (an LFO's phase, a filter's state, a delay line) keep it in
 *     static variables inside their function. That memory has to survive between
 *     samples and between interrupts. It also means each of these effects can appear
 *     only ONCE per sample in the chain: two fx_echo() calls would share one delay line.
 *   - Everything here runs inside the DMA interrupt, 48000 times a second. No printf,
 *     no waiting, no malloc. The build is -O0, so the code also avoids slow maths library
 *     calls (sinf, tanhf) and uses cheap approximations that sound the same.
 */
#include "fx.h"

/* ============================================================================================
 *  SHARED: low-frequency oscillator
 * ============================================================================================ */

/* An LFO is a slow wave (a few Hz) used to move a parameter: volume for tremolo, filter
 * cutoff for wah, delay time for chorus. `phase` goes 0 -> 1 once per cycle and is owned by
 * the calling effect. Each sample it advances by rate/fs: at 6 Hz that's 6/48000 per sample.
 *
 * Returns a sine-shaped value, -1 .. +1. It uses the parabola 4t(1 - |t|) instead of
 * sinf(): it's within about 6% of a real sine, which you can't hear on an LFO, and it costs
 * a few multiplies instead of a library call. */
static float lfo(float *phase, float rate_hz)
{
    *phase += rate_hz / FX_FS;
    if (*phase >= 1.0f) *phase -= 1.0f;

    float t = 2.0f * *phase - 1.0f;           /* -1 .. +1 */
    float abs_t = t < 0.0f ? -t : t;
    return 4.0f * t * (1.0f - abs_t);         /* 0 at t = -1, 0, +1; peaks of +-1 at t = +-0.5 */
}

/* ============================================================================================
 *  GAIN: volume
 * ============================================================================================ */

/* Multiply every sample by a constant. 2.0 = twice the amplitude = +6 dB, 0.5 = -6 dB.
 * Going above 1.0 can push loud samples past full scale; audio.c clips them on the way out. */
float fx_gain(float x, float gain)
{
    return x * gain;
}

/* ============================================================================================
 *  DISTORTION: soft clipping (Klang "Shaping")
 * ============================================================================================ */

/* tanh() squashes any input into -1 .. +1: nearly straight for small values, flattening
 * smoothly towards +-1 for big ones. This rational version matches tanh closely up to
 * |x| = 3 (where it reaches exactly 1) and is held at +-1 beyond that. */
static float tanh_approx(float x)
{
    if (x >  3.0f) return  1.0f;
    if (x < -3.0f) return -1.0f;
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* Klang's softclip: tanh(drive * x) / tanh(drive).
 * Multiplying by `drive` pushes the signal further into tanh's curved region, so more of
 * the waveform gets rounded off (rounded-off peaks = added harmonics = distortion).
 * Dividing by tanh(drive) rescales so a full-scale input still gives full-scale output.
 * drive must be > 0. Around 1 is a gentle warmth, 5 and up is fuzz. */
float fx_softclip(float x, float drive)
{
    return tanh_approx(drive * x) / tanh_approx(drive);
}

/* ============================================================================================
 *  TREMOLO: LFO on the volume (Klang "Tremolo")
 * ============================================================================================ */

/* The gain swings between 1 and (1 - 2*depth), `rate_hz` times a second.
 * depth 0 = no effect, 0.25 = gain swings 1 .. 0.5, 0.5 = gain swings 1 .. 0 (full chop). */
float fx_tremolo(float x, float rate_hz, float depth)
{
    static float phase;

    float mod = lfo(&phase, rate_hz) * depth + (1.0f - depth);
    return x * mod;
}

/* ============================================================================================
 *  WAH: LFO-swept resonant low-pass filter (Klang "WahWah")
 * ============================================================================================ */

/* A low-pass filter lets frequencies below its cutoff through and cuts those above.
 * With resonance (q > 0.7 or so) it also boosts a peak right at the cutoff. Sweeping that
 * peak up and down is the "wah" vowel sound.
 *
 * The filter is a Chamberlin state-variable filter: two integrators in a loop. `low` and
 * `band` are its memory (static, carried from sample to sample). Each sample:
 *   low  += f * band                    integrate band -> low-pass output
 *   high  = x - low - band / q          what's left over = high-pass
 *   band += f * high                    integrate high -> band-pass
 * f sets the cutoff (f = 2*sin(pi*fc/fs), approximately 2*pi*fc/fs for fc well below fs).
 * 1/q sets the damping: smaller damping = taller resonant peak.
 *
 * Cutoff = m^2 * freq_hz, where m is the LFO mapped to 0 .. 1. Squaring makes the sweep
 * linger at the low end, which sounds more like a foot rocking a pedal.
 * Keep freq_hz below about 5 kHz, where the approximation for f is still good and the
 * filter stays stable. q: 0.7 = smooth, 2-5 = vocal, 10 = whistly. */
float fx_wah(float x, float freq_hz, float q, float rate_hz)
{
    static float phase, low, band;

    float m  = lfo(&phase, rate_hz) * 0.5f + 0.5f;    /* 0 .. 1 */
    float fc = m * m * freq_hz + 20.0f;               /* +20 Hz: never sweep all the way to 0 */
    float f  = 6.2831853f * fc / FX_FS;

    low += f * band;
    float high = x - low - band / q;
    band += f * high;
    return low;
}

/* ============================================================================================
 *  ECHO: feedback delay line (Klang "Echo")
 * ============================================================================================ */

/* A delay line is a circular buffer of past samples. `pos` is where this sample gets
 * written; the sample from `time_s` ago is `d` slots behind it (wrapping around the end).
 *
 * Klang's echo: out = in + delayed * feedback, then out (not in) goes into the line.
 * Because the echoes themselves are stored, they come back again, each one quieter by
 * `feedback`: repeating, fading echoes. feedback must stay below 1 or they grow forever.
 *
 * The buffer is 19200 floats = 0.4 s = 75 KB of the 128 KB RAM. That's why time is capped. */
#define ECHO_MAX_SAMPLES  19200

float fx_echo(float x, float time_s, float feedback)
{
    static float line[ECHO_MAX_SAMPLES];
    static int pos;

    int d = (int)(time_s * FX_FS);                    /* delay in samples */
    if (d < 1) d = 1;
    if (d > ECHO_MAX_SAMPLES) d = ECHO_MAX_SAMPLES;

    int read = pos - d;
    if (read < 0) read += ECHO_MAX_SAMPLES;           /* wrap around the start */

    float y = x + line[read] * feedback;              /* read the old sample before overwriting */
    line[pos] = y;
    if (++pos == ECHO_MAX_SAMPLES) pos = 0;
    return y;
}

/* ============================================================================================
 *  CHORUS: three LFO-modulated delays mixed with the dry signal (Klang "Chorus")
 * ============================================================================================ */

/* A chorus imitates several players who are never quite in time or in tune. Each voice is
 * the input delayed by ~10-14 ms, and an LFO keeps nudging that delay longer and shorter.
 * A delay that's getting longer plays slightly flat, and one getting shorter plays slightly
 * sharp: that slow pitch wobble against the dry signal is the shimmer.
 *
 * From Klang: three voices with LFOs at slightly different rates (2.5, 3, 3.5 Hz) so they
 * drift against each other, mixed as 0.5 * (dry + v1 + v2 + v3). Klang sweeps 0-1 ms
 * (closer to a flanger); here the voices sit at 10/12/14 ms, the classic chorus range.
 *
 * The delay changes smoothly, so it usually falls between two stored samples. Reading
 * just the nearest one would make the pitch wobble crackle, so the two neighbours are
 * blended in proportion (linear interpolation).
 *
 * Buffer: 1024 floats = 21 ms (4 KB). It's a power of two so the index can wrap with
 * & (CHORUS_LEN - 1) instead of an if, which also handles negative indexes. */
#define CHORUS_LEN       1024
#define CHORUS_MAX_DEPTH 4.0f    /* ms: 14 + 4 = 18 ms max = 864 samples, inside the buffer */

float fx_chorus(float x, float depth_ms)
{
    static float line[CHORUS_LEN];
    static int pos;
    static float phase[3];
    static const float rate_hz[3] = { 2.5f, 3.0f, 3.5f };
    static const float base_ms[3] = { 10.0f, 12.0f, 14.0f };

    if (depth_ms > CHORUS_MAX_DEPTH) depth_ms = CHORUS_MAX_DEPTH;
    if (depth_ms < 0.0f) depth_ms = 0.0f;

    line[pos] = x;
    float sum = x;                                    /* dry signal */

    for (int v = 0; v < 3; v++) {
        float d_ms = base_ms[v] + lfo(&phase[v], rate_hz[v]) * depth_ms;
        float d    = d_ms * (FX_FS / 1000.0f);        /* delay in samples, with a fraction */
        int   di   = (int)d;
        float frac = d - (float)di;

        float newer = line[(pos - di)     & (CHORUS_LEN - 1)];
        float older = line[(pos - di - 1) & (CHORUS_LEN - 1)];
        sum += newer + (older - newer) * frac;        /* blend the two neighbours */
    }

    pos = (pos + 1) & (CHORUS_LEN - 1);
    return 0.5f * sum;
}
