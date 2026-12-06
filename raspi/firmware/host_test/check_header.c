/* Confirms dvx_default_preset.h and build/mean.dvx carry identical coefficients. */
#include "dvx.h"
#include "dvx_default_preset.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv)
{
    static dvx_blob_t b;
    FILE *f = fopen(argc > 1 ? argv[1] : "build/mean.dvx", "rb");
    if (!f || fread(&b, 1, sizeof b, f) != sizeof b) { puts("cannot read blob"); return 1; }
    int same = memcmp(&b.coefs, &dvx_default_preset, sizeof b.coefs) == 0;
    printf("header vs blob: %s (delay n=%ld)\n", same ? "identical" : "DIFFERENT", (long)dvx_default_preset.delay.n);
    return !same;
}
