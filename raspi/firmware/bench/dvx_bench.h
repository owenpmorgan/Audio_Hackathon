/*
 * dvx_bench.h - self-contained benchmark / smoke test for the dvx chain.
 * Runs the built-in default preset (prior mean) on a deterministic synthetic
 * vocal-like signal, prints output RMS/peak (compare host vs board) and, if a
 * cycle counter is supplied, cycles per block vs the real-time budget.
 */
#ifndef DVX_BENCH_H
#define DVX_BENCH_H
#include <stdint.h>

typedef void (*dvx_print_fn)(const char *line);   /* prints one line, no '\n' needed */
typedef uint32_t (*dvx_cycles_fn)(void);           /* free-running cycle counter or NULL */

/* fs_budget: sample rate used for the real-time budget (e.g. 48000).
 * Returns 0 if output is finite and within expected range, nonzero otherwise. */
int dvx_bench_run(dvx_print_fn print, dvx_cycles_fn cycles, uint32_t cpu_hz, uint32_t fs_budget);

#endif
