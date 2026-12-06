/* Host build of the same benchmark: prints the reference checksum to compare with the board. */
#include "dvx_bench.h"
#include <stdio.h>

static void pr(const char *s) { puts(s); }

int main(void) { return dvx_bench_run(pr, NULL, 0, 0); }
