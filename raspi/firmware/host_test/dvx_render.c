/*
 * Host harness: render raw float32 mono through dvx with a coefficient blob.
 *   dvx_render coefs.dvx in.f32 out.f32 [block]
 * out.f32 is interleaved stereo float32. Prints per-block op timing on host.
 */
#include "dvx.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static void *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); *len = ftell(f); fseek(f, 0, SEEK_SET);
    void *buf = malloc(*len);
    if (fread(buf, 1, *len, f) != (size_t)*len) { perror("read"); exit(1); }
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: %s coefs.dvx in.f32 out.f32 [block]\n", argv[0]); return 2; }
    int block = argc > 4 ? atoi(argv[4]) : 32;
    long blen, ilen;
    void *blob = slurp(argv[1], &blen);
    float *x = slurp(argv[2], &ilen);
    long n = ilen / 4;

    static dvx_t s;               /* large: keep off the stack */
    dvx_init(&s);
    int rc = dvx_load_blob(&s, blob, (uint32_t)blen);
    if (rc) { fprintf(stderr, "blob rejected (%d)\n", rc); return 1; }
    if (s.clamped) fprintf(stderr, "warning: clamped flags 0x%x\n", s.clamped);

    float *y = malloc(n * 2 * sizeof(float));
    float l[DVX_MAX_BLOCK], r[DVX_MAX_BLOCK];
    clock_t t0 = clock();
    for (long i = 0; i < n; i += block) {
        int m = (int)((n - i) < block ? (n - i) : block);
        dvx_process(&s, x + i, l, r, m);
        for (int j = 0; j < m; j++) { y[2 * (i + j)] = l[j]; y[2 * (i + j) + 1] = r[j]; }
    }
    double sec = (double)(clock() - t0) / CLOCKS_PER_SEC;
    FILE *f = fopen(argv[3], "wb");
    fwrite(y, sizeof(float), n * 2, f);
    fclose(f);
    fprintf(stderr, "rendered %ld samples, latency %d, host %.1fx realtime, state %zu bytes\n",
            n, s.la_n, (n / (double)DVX_SR) / (sec > 0 ? sec : 1e-9), sizeof(dvx_t));
    return 0;
}
