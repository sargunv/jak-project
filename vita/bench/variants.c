/* The four variants of the generated code, each with its symbols renamed (see bench.c). */
#include "bench.h"

#define BENCH_VARIANT(sfx, idx)                                     \
  uint8_t* g2c_mem_##sfx;                                           \
  uint64_t* g2c_pp_ptr_##sfx;                                       \
  uint32_t g2c_rt_symbol_##sfx(const char* name);                   \
  uint32_t g2c_rt_symbol_##sfx(const char* name) {                  \
    return bench_rt_symbol(idx, name);                              \
  }                                                                 \
  uint32_t g2c_rt_static_##sfx(const char* obj, int seg, int off);  \
  uint32_t g2c_rt_static_##sfx(const char* obj, int seg, int off) { \
    return bench_rt_static(idx, obj, seg, off);                     \
  }                                                                 \
  extern const g2c_file_info g2c_math_info_##sfx;                   \
  extern const g2c_file_info g2c_vector_info_##sfx;                 \
  extern const g2c_file_info g2c_res_info_##sfx;

BENCH_VARIANT(c64, 0)
BENCH_VARIANT(ll64, 1)
BENCH_VARIANT(lln, 2)
BENCH_VARIANT(llt, 3)

#define BENCH_DEF(name, gpr32, sfx)                                     \
  {                                                                     \
    name, gpr32, &g2c_mem_##sfx, &g2c_pp_ptr_##sfx, {                   \
      &g2c_math_info_##sfx, &g2c_vector_info_##sfx, &g2c_res_info_##sfx \
    }                                                                   \
  }

const bench_variant_def bench_variant_defs[BENCH_NVARIANTS] = {
    BENCH_DEF("C", 0, c64),
    BENCH_DEF("LLVM", 0, ll64),
    BENCH_DEF("LLVM narrow", 0, lln),
    BENCH_DEF("LLVM typed", 0, llt),
};
