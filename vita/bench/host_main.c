/* The bench on the desktop, to check it and get the desktop's results (vita/scripts/llvm-spike.py).
   Usage: bench [--quick | --checks] [--fz]
     --checks: no timings
     --fz: flush denormals to zero, as Vita3K does (arm64 and x86-64 only), to compare its log */
#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "bench.h"

uint64_t bench_now_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void bench_log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  putchar('\n');
  fflush(stdout);
}

int main(int argc, char** argv) {
  int quick = 0;
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--quick") == 0) {
      quick = 1;
    } else if (strcmp(argv[i], "--checks") == 0) {
      quick = 2;
    } else if (strcmp(argv[i], "--fz") == 0) {
#if defined(__aarch64__)
      uint64_t fpcr;
      __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
      fpcr |= 1ull << 24; /* FZ */
      __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__)
      unsigned mxcsr;
      __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
      mxcsr |= 0x8040; /* FTZ, DAZ */
      __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
#else
      bench_log("--fz: not supported here");
      return 2;
#endif
    }
  }
  bench_log("goal2c bench (C against LLVM IR), desktop");
  return bench_run(quick);
}
