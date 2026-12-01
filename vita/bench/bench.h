/*
 * Phase 0 bench: the same GOAL code translated by goal2c to C (built with VitaSDK's gcc) and to
 * LLVM IR (built with clang), run side by side. See bench.c and docs/vita/README.md.
 *
 * The layout follows jak-vita's vita/bench (https://github.com/Diegoio68/jak-vita, ISC): each
 * variant links its own copy of the generated files, with its symbols renamed, against a fake
 * GOAL memory of its own.
 */
#ifndef OG_BENCH_H
#define OG_BENCH_H

#include <stdint.h>

#include "goal2c_rt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BENCH_NFILES 3    /* math, vector, res */
#define BENCH_NVARIANTS 4 /* C, LLVM, LLVM narrowed, LLVM narrowed with typed calls */

typedef struct {
  const char* name;
  int gpr32; /* 32-bit GPRs (G2C_GPR32): not equivalent; no variant uses them now */
  uint8_t** mem;
  uint64_t** pp;
  const g2c_file_info* files[BENCH_NFILES];
} bench_variant_def;

/* variants.c */
extern const bench_variant_def bench_variant_defs[BENCH_NVARIANTS];

/* what each variant's renamed g2c_rt_symbol / g2c_rt_static call */
uint32_t bench_rt_symbol(int variant, const char* name);
uint32_t bench_rt_static(int variant, const char* obj, int seg, int offset);

/* the platform's: a microsecond clock and a log line (printf-style, no newline needed) */
uint64_t bench_now_us(void);
void bench_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/* runs the checks and the timings; returns 0 when every check passed. quick: 1 for fewer, shorter
   timing runs (for Vita3K, whose timings mean nothing), 2 for none (the checks only). */
int bench_run(int quick);

#ifdef __cplusplus
}
#endif

#endif
