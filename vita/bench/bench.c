/*
 * The bench: goal2c's C against its LLVM IR, and the IR with 64-bit registers against narrowed
 * ones, on the same GOAL code (docs/vita/ROADMAP.md).
 *
 * Files: engine/math/math.gc (scalar math, a chain of calls into pc-rand), engine/math/vector.gc
 * (vector math through 128-bit registers) and engine/entity/res.gc (the call-heavy one: methods
 * called through type objects, 64-bit integer work on names and tag pairs, 128-bit arguments and
 * returns, and a bubble sort). Each is linked four times: C (gcc), LLVM IR (clang) with 64-bit
 * GPRs, the IR narrowed where exact (GOAL2C_NARROW=1), and the IR narrowed by GOAL type too with
 * the typed calling convention (GOAL2C_NARROW=2, GOAL2C_TYPED_CALLS=1, 32-bit pointers: the
 * Vita's). On a 64-bit desktop that last one is built without the 32-bit pointer assumption,
 * which goal2c's stack addresses there break (goalc/c_backend/LLVMNarrow.h).
 *
 * Each variant gets its own fake GOAL memory with the same layout, so every GOAL address is the
 * same in all four:
 *   0x10000  symbols, 16 bytes apart, in name order; their name strings' pointers 0x20000 above
 *            (SYM_TO_STRING_OFFSET in gcommon.gc)
 *   0x40000  segment data of goalc's objects (so statics hold their constants; pointers in them
 *            aren't linked), type objects, strings, the test data
 *   0xC0000  function objects, which hold host pointers (left out of the memory digest): the
 *            64-bit entry, then the typed entry and its signature's code when there is one
 * The kernel functions the files call (pc-rand, type-type?) are native stand-ins.
 *
 * Checks: every case returns the same in C and LLVM, and in LLVM and each narrowed LLVM (bit for
 * bit), and their memories match after each case (so a function's writes are compared even when
 * a later case overwrites them);
 * math.gc's cases also against goalc's results on the desktop, when known.
 * Timings: ns per call, median of several runs, variants alternated. Code sizes: bytes of code of
 * each file in each variant (bench_sizes.h, measured when the bench was built).
 *
 * Built with -DBENCH_TRACE, it also logs the digests of LLVM and LLVM typed after each case, and of
 * each 4 KB page before the first (with -DBENCH_TRACE_DUMP=<address>, that page's bytes too), to
 * find where two machines part.
 */
#include "bench.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bench_data.h"
#if __has_include("bench_sizes.h")
#include "bench_sizes.h"
#define HAVE_SIZES 1
#endif

#define MEM_SIZE 0x100000u
#define SYM_BASE 0x10000u
#define SYM_MAX 1024
#define SYM_NAME 64
#define SYM_TO_STRING 0x20000u
#define DATA_BASE 0x40000u
#define FOBJ_BASE 0xC0000u

typedef struct {
  const bench_variant_def* def;
  uint8_t* mem;
  void* block;
  uint64_t pp;
  uint32_t bump, fbump;
  uint32_t seg_base[BENCH_NOBJS][3];
} variant;

static variant g_v[BENCH_NVARIANTS];
static int g_cur; /* the variant running: the natives use its memory */
/* pc-rand: counter * 7919, as goalc-test's reference; one counter per variant */
static uint64_t g_rand_counter[BENCH_NVARIANTS];
static int g_traps; /* calls to an undefined function */
static int g_failures;

/* ---- symbols: collected from every variant's link first, then placed in name order ---- */
static int g_collect = 1;
static char g_names[SYM_MAX][SYM_NAME];
static int g_nnames;

static int find_name(const char* name) {
  int lo = 0, hi = g_nnames - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    int c = strcmp(g_names[mid], name);
    if (c == 0) {
      return mid;
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  return -1;
}

static void add_name(const char* name) {
  for (int i = 0; i < g_nnames; i++) {
    if (strcmp(g_names[i], name) == 0) {
      return;
    }
  }
  if (g_nnames >= SYM_MAX || strlen(name) >= SYM_NAME) {
    bench_log("ERROR too many symbols, or too long: %s", name);
    exit(1);
  }
  strcpy(g_names[g_nnames++], name);
}

static int cmp_names(const void* a, const void* b) {
  return strcmp((const char*)a, (const char*)b);
}

static uint32_t sym(const char* name) {
  int i = find_name(name);
  if (i < 0) {
    bench_log("ERROR unknown symbol %s", name);
    exit(1);
  }
  return SYM_BASE + 16u * (uint32_t)i;
}

uint32_t bench_rt_symbol(int vi, const char* name) {
  (void)vi;
  if (g_collect) {
    add_name(name);
    return 0;
  }
  return sym(name);
}

static int find_obj(const char* name) {
  for (int i = 0; i < BENCH_NOBJS; i++) {
    if (strcmp(bench_objs[i].name, name) == 0) {
      return i;
    }
  }
  return -1;
}

uint32_t bench_rt_static(int vi, const char* obj, int seg, int offset) {
  if (g_collect) {
    return 0;
  }
  int o = find_obj(obj);
  if (o < 0 || seg < 0 || seg > 2) {
    bench_log("ERROR static of unknown object %s seg %d", obj, seg);
    exit(1);
  }
  return g_v[vi].seg_base[o][seg] + (uint32_t)offset;
}

/* ---- the bench's own access to a variant's memory ---- */
static uint32_t ld32(variant* v, uint32_t a) {
  uint32_t x;
  memcpy(&x, v->mem + a, 4);
  return x;
}
static void st32(variant* v, uint32_t a, uint32_t x) {
  memcpy(v->mem + a, &x, 4);
}
static void st16(variant* v, uint32_t a, uint16_t x) {
  memcpy(v->mem + a, &x, 2);
}
static void st64(variant* v, uint32_t a, uint64_t x) {
  memcpy(v->mem + a, &x, 8);
}
static void stf(variant* v, uint32_t a, float f) {
  memcpy(v->mem + a, &f, 4);
}
static uint32_t fbits(float f) {
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}

static uint32_t alloc(variant* v, uint32_t size, uint32_t align) {
  uint32_t a = (v->bump + align - 1) & ~(align - 1);
  v->bump = a + size;
  if (v->bump > FOBJ_BASE) {
    bench_log("ERROR fake GOAL memory full");
    exit(1);
  }
  return a;
}

/* a basic: the type tag 4 bytes before the address */
static uint32_t alloc_basic(variant* v, uint32_t type, uint32_t size) {
  uint32_t a = alloc(v, size + 4, 16) + 4;
  st32(v, a - 4, type);
  return a;
}

/* a function object: the native pointer where its code would be (G2C_NATIVE_FN), then for the
   typed calling convention the typed entry and its signature's code, as the Vita's runtime puts
   them (game/vita/vita_kernel.cpp), in words of a pointer's size */
static uint32_t function_object_typed(variant* v, void* native, void* typed, uint32_t sig) {
  uint32_t a = v->fbump;
  v->fbump += 32;
  if (v->fbump > MEM_SIZE) {
    bench_log("ERROR no room for function objects");
    exit(1);
  }
  memset(v->mem + a, 0, 32);
  memcpy(v->mem + a, &native, sizeof(native));
  if (typed) {
    memcpy(v->mem + a + sizeof(void*), &typed, sizeof(typed));
    memcpy(v->mem + a + 2 * sizeof(void*), &sig, sizeof(sig));
  }
  return a;
}

static uint32_t function_object(variant* v, void* native) {
  return function_object_typed(v, native, NULL, 0);
}

/* ---- native stand-ins for kernel functions, for 64- and 32-bit GPRs ---- */
static uint64_t n_trap64(void) {
  g_traps++;
  return 0;
}
static uint32_t n_trap32(void) {
  g_traps++;
  return 0;
}
static uint64_t n_pc_rand64(void) {
  g_rand_counter[g_cur]++;
  return g_rand_counter[g_cur] * 7919u;
}
static uint32_t n_pc_rand32(void) {
  g_rand_counter[g_cur]++;
  return (uint32_t)(g_rand_counter[g_cur] * 7919u);
}
static int type_type(uint32_t child, uint32_t parent) {
  variant* v = &g_v[g_cur];
  uint32_t end = ld32(v, sym("object"));
  while (child != end && child != 0) {
    if (child == parent) {
      return 1;
    }
    child = ld32(v, child + 4);
  }
  return 0;
}
static uint64_t n_type_type64(uint64_t child, uint64_t parent) {
  return type_type((uint32_t)child, (uint32_t)parent) ? sym("#t") : sym("#f");
}
static uint32_t n_type_type32(uint32_t child, uint32_t parent) {
  return type_type(child, parent) ? sym("#t") : sym("#f");
}

/* ---- types (OpenGOAL's layout: symbol, parent, size, psize, heap-base, allocated-length, then
   the method table at +16) ---- */
typedef struct {
  const char* name;
  const char* parent;
  uint16_t size;
  int methods;
} type_def;

static const type_def k_types[] = {
    {"object", "object", 4, 9},     {"structure", "object", 4, 9},  {"basic", "structure", 4, 9},
    {"symbol", "basic", 4, 9},      {"type", "basic", 16, 9},       {"string", "basic", 8, 9},
    {"function", "basic", 4, 9},    {"integer", "object", 8, 9},    {"sinteger", "integer", 8, 9},
    {"uinteger", "integer", 8, 9},  {"int64", "sinteger", 8, 9},    {"int32", "sinteger", 4, 9},
    {"int16", "sinteger", 2, 9},    {"int8", "sinteger", 1, 9},     {"uint64", "uinteger", 8, 9},
    {"uint32", "uinteger", 4, 9},   {"uint16", "uinteger", 2, 9},   {"uint8", "uinteger", 1, 9},
    {"uint128", "uinteger", 16, 9}, {"binteger", "integer", 8, 9},  {"float", "object", 4, 9},
    {"pair", "object", 8, 9},       {"vector", "structure", 16, 9}, {"array", "basic", 16, 9},
    {"res-tag", "uint128", 16, 9},  {"res-lump", "basic", 32, 22},
};
#define NTYPES ((int)(sizeof(k_types) / sizeof(k_types[0])))

/* names the bench needs beside the ones the files link */
static const char* const k_extra_names[] = {
    "#f",        "#t",           "pc-rand",    "type-type?", "base",      "exact",
    "interp",    "alt-actor",    "cam-notice", "flags-mask", "speed-max", "speed-maz",
    "rotoffset", "scale-factor", "vel-curve",  "vis-dist",   "wide-mask", "missing-name",
};
/* the res-lump's tags: names (alphabetic order is the binary search's order of the first 8 chars
   as an integer only when they differ in their first bytes, as they do here) and element types */
typedef struct {
  const char* name;
  const char* type;
  int count;
} tag_def;
static const tag_def k_tags[] = {
    {"alt-actor", "float", 1},     {"cam-notice", "int64", 2}, {"flags-mask", "int32", 3},
    {"speed-max", "uint8", 4},     {"speed-maz", "vector", 2}, {"rotoffset", "float", 4},
    {"scale-factor", "uint32", 1}, {"vel-curve", "int16", 2},  {"vis-dist", "uint64", 2},
    {"wide-mask", "uint128", 1},
};
#define NTAGNAMES 10
#define NKEYS 3
#define NTAGS (NTAGNAMES * NKEYS)

/* ---- per-variant state: memory, link, types, functions ---- */
static const g2c_func_entry* find_fn(variant* v, const char* name) {
  for (int f = 0; f < BENCH_NFILES; f++) {
    for (const g2c_func_entry* e = v->def->files[f]->funcs; e->name; e++) {
      if (strcmp(e->name, name) == 0) {
        return e;
      }
    }
  }
  bench_log("ERROR %s: no function %s", v->def->name, name);
  exit(1);
}

static uint32_t type_of(variant* v, const char* name) {
  return ld32(v, sym(name));
}

static void setup_memory(variant* v) {
  v->block = malloc(MEM_SIZE + 64);
  if (!v->block) {
    bench_log("ERROR out of memory");
    exit(1);
  }
  v->mem = (uint8_t*)(((uintptr_t)v->block + 63) & ~(uintptr_t)63);
  memset(v->mem, 0, MEM_SIZE);
  *v->def->mem = v->mem;
  *v->def->pp = &v->pp;
  v->bump = DATA_BASE;
  v->fbump = FOBJ_BASE;
  /* address 0: a function object that traps (an undefined symbol's value is 0) */
  void* trap = v->def->gpr32 ? (void*)n_trap32 : (void*)n_trap64;
  memcpy(v->mem, &trap, sizeof(trap));
  for (int o = 0; o < BENCH_NOBJS; o++) {
    for (int s = 0; s < 3; s++) {
      uint32_t a = alloc(v, bench_objs[o].size[s] ? bench_objs[o].size[s] : 16, 16);
      memcpy(v->mem + a, bench_objs[o].seg[s], bench_objs[o].size[s]);
      v->seg_base[o][s] = a;
    }
  }
}

static void setup_types_and_functions(variant* v) {
  /* #f and #t hold themselves */
  st32(v, sym("#f"), sym("#f"));
  st32(v, sym("#t"), sym("#t"));
  for (int i = 0; i < NTYPES; i++) {
    const type_def* t = &k_types[i];
    uint32_t tt = type_of(v, "type"); /* 0 until type itself exists: fixed below */
    uint32_t a = alloc_basic(v, tt, 16 + 4u * (uint32_t)t->methods);
    st32(v, sym(t->name), a);
    st32(v, a + 0, sym(t->name));
    st32(v, a + 4, type_of(v, t->parent));
    st16(v, a + 8, t->size);
    st16(v, a + 10, t->size);
    st16(v, a + 14, (uint16_t)t->methods);
    for (int m = 0; m < t->methods; m++) {
      st32(v, a + 16 + 4u * (uint32_t)m, 0); /* traps */
    }
  }
  for (int i = 0; i < NTYPES; i++) {
    uint32_t a = type_of(v, k_types[i].name);
    st32(v, a - 4, type_of(v, "type"));
    st32(v, a + 4, type_of(v, k_types[i].parent));
  }
  /* every symbol's name, as a GOAL string */
  for (int i = 0; i < g_nnames; i++) {
    uint32_t len = (uint32_t)strlen(g_names[i]);
    uint32_t s = alloc_basic(v, type_of(v, "string"), 4 + ((len + 1 + 15) & ~15u));
    st32(v, s, len);
    memcpy(v->mem + s + 4, g_names[i], len);
    st32(v, SYM_BASE + 16u * (uint32_t)i + SYM_TO_STRING, s);
  }
  /* the translated functions: in the symbol of their name, or in their type's method table */
  for (int f = 0; f < BENCH_NFILES; f++) {
    for (const g2c_func_entry* e = v->def->files[f]->funcs; e->name; e++) {
      if (e->flags & (G2C_FN_TOP_LEVEL | G2C_FN_UNTRANSLATED)) {
        continue; /* the all-native runtime's entries: the bench doesn't run top levels */
      }
      uint32_t fo = function_object_typed(v, e->fn, e->fn_typed, e->typed_sig);
      int id;
      char tname[SYM_NAME];
      if (sscanf(e->name, "(method %d %63[^)])", &id, tname) == 2) {
        uint32_t t = find_name(tname) < 0 ? 0 : type_of(v, tname);
        if (!t) {
          continue; /* a method of a type the bench doesn't make */
        }
        st32(v, t + 16 + 4u * (uint32_t)id, fo);
      } else {
        st32(v, sym(e->name), fo);
      }
    }
  }
  st32(v, sym("pc-rand"),
       function_object(v, v->def->gpr32 ? (void*)n_pc_rand32 : (void*)n_pc_rand64));
  st32(v, sym("type-type?"),
       function_object(v, v->def->gpr32 ? (void*)n_type_type32 : (void*)n_type_type64));
}

/* ---- test data ---- */
#define NVEC 16
static uint32_t g_vec, g_out, g_seek, g_buf, g_lump, g_tags; /* the same in every variant */
static uint32_t g_zero, g_wdiff; /* (0 0 0 0), and V(0) with another w */
static uint8_t g_unsorted[NTAGS * 16];

static uint32_t lcg(uint32_t* s) {
  *s = *s * 1664525u + 1013904223u;
  return *s >> 8;
}
static float lcg_float(uint32_t* s, float lo, float hi) {
  return lo + (hi - lo) * (float)(lcg(s) & 0xffff) / 65535.0f;
}

static void setup_data(variant* v) {
  uint32_t seed = 12345;
  g_vec = alloc(v, 16 * NVEC, 16);
  for (int i = 0; i < NVEC; i++) {
    for (int k = 0; k < 3; k++) {
      stf(v, g_vec + 16u * i + 4u * k, lcg_float(&seed, -10.0f, 10.0f));
    }
    stf(v, g_vec + 16u * i + 12, 1.0f);
  }
  g_out = alloc(v, 16 * 4, 16);
  g_seek = alloc(v, 16, 16);
  stf(v, g_seek, 1.0f);
  g_buf = alloc(v, 256, 16);
  g_zero = alloc(v, 16, 16);
  g_wdiff = alloc(v, 16, 16);
  memcpy(v->mem + g_wdiff, v->mem + g_vec, 12);
  stf(v, g_wdiff + 12, 2.0f);

  /* res-lump: 8 names x 3 key frames (0, 10, 20), data inline after the tags */
  uint32_t data_size = 0;
  for (int t = 0; t < NTAGNAMES; t++) {
    uint16_t sz = k_types[0].size;
    for (int i = 0; i < NTYPES; i++) {
      if (strcmp(k_types[i].name, k_tags[t].type) == 0) {
        sz = k_types[i].size;
      }
    }
    data_size += NKEYS * ((sz * (uint32_t)k_tags[t].count + 15u) & ~15u);
  }
  g_lump = alloc_basic(v, type_of(v, "res-lump"), 28);
  g_tags = alloc(v, 16 * NTAGS, 16);
  uint32_t data = alloc(v, data_size, 16);
  st32(v, g_lump + 0, NTAGS);
  st32(v, g_lump + 4, NTAGS);
  st32(v, g_lump + 8, data);
  st32(v, g_lump + 12, data + data_size);
  st32(v, g_lump + 16, data_size);
  st32(v, g_lump + 20, 0);
  st32(v, g_lump + 24, g_tags);
  /* tags in a scrambled order (sort! puts them back), data after */
  uint32_t off = 0;
  int slot = 0;
  for (int t = 0; t < NTAGNAMES; t++) {
    uint32_t ty = type_of(v, k_tags[t].type);
    uint16_t sz = (uint16_t)ld32(v, ty + 8);
    sz &= 0xffff;
    for (int k = 0; k < NKEYS; k++) {
      int pos = (slot * 7 + 3) % NTAGS; /* 7 is prime to 24: a permutation */
      slot++;
      uint32_t tag = g_tags + 16u * (uint32_t)pos;
      st32(v, tag + 0, sym(k_tags[t].name));
      stf(v, tag + 4, 10.0f * (float)k);
      st32(v, tag + 8, ty);
      st16(v, tag + 12, (uint16_t)off);
      st16(v, tag + 14, (uint16_t)(k_tags[t].count | 0x8000)); /* inlined? */
      uint32_t bytes = sz * (uint32_t)k_tags[t].count;
      for (uint32_t b = 0; b < bytes; b += 4) {
        uint32_t x = lcg(&seed);
        if (strcmp(k_tags[t].type, "float") == 0 || strcmp(k_tags[t].type, "vector") == 0) {
          x = fbits(lcg_float(&seed, -100.0f, 100.0f));
        }
        uint32_t keep = bytes - b < 4 ? bytes - b : 4;
        memcpy(v->mem + data + off + b, &x, keep);
      }
      if (strcmp(k_tags[t].type, "int64") == 0) {
        /* large 64-bit values, for the 64-bit interpolation */
        for (int e = 0; e < k_tags[t].count; e++) {
          uint64_t x = ((uint64_t)lcg(&seed) << 24) ^ lcg(&seed);
          st64(v, data + off + 8u * (uint32_t)e, x);
        }
      }
      off += (bytes + 15u) & ~15u;
    }
  }
  memcpy(g_unsorted, v->mem + g_tags, sizeof(g_unsorted));
}

/* ---- cases: one call each ---- */
typedef struct {
  const char* fn;
  uint64_t args[8];
  int has_q;
  g2c_q q; /* the 128-bit argument, for the functions with one */
  int resort;
} bench_case;

#define MAX_CASES 1024
static bench_case g_cases[MAX_CASES];
static int g_ncases;
static int g_math_first, g_math_count;

typedef struct {
  const char* label;
  const char* fn;
  int first, count; /* cases */
} group;
#define MAX_GROUPS 32
static group g_groups[MAX_GROUPS];
static int g_ngroups;

static bench_case* add_case(const char* fn) {
  if (g_ncases >= MAX_CASES) {
    bench_log("ERROR too many cases");
    exit(1);
  }
  bench_case* c = &g_cases[g_ncases++];
  memset(c, 0, sizeof(*c));
  c->fn = fn;
  return c;
}

static void begin_group(const char* label, const char* fn) {
  g_groups[g_ngroups].label = label;
  g_groups[g_ngroups].fn = fn;
  g_groups[g_ngroups].first = g_ncases;
}
static void end_group(void) {
  g_groups[g_ngroups].count = g_ncases - g_groups[g_ngroups].first;
  g_ngroups++;
}

/* math.gc's case list (test/goal2c/math_cases.txt), in order, then groups over its inputs */
static void math_cases(void) {
  g_math_first = g_ncases;
  for (int i = 0; i < BENCH_NMATH; i++) {
    bench_case* c = add_case(bench_math_cases[i].fn);
    memcpy(c->args, bench_math_cases[i].args, sizeof(c->args));
  }
  g_math_count = g_ncases - g_math_first;
  static const char* const timed[] = {"truncate",   "log2",    "seekl",
                                      "seek",       "lerp",    "lerp-clamp",
                                      "lerp-scale", "rand-vu", "rand-vu-int-range"};
  for (size_t t = 0; t < sizeof(timed) / sizeof(timed[0]); t++) {
    begin_group(timed[t], timed[t]);
    for (int i = 0; i < BENCH_NMATH; i++) {
      if (strcmp(bench_math_cases[i].fn, timed[t]) == 0) {
        bench_case* c = add_case(timed[t]);
        memcpy(c->args, bench_math_cases[i].args, sizeof(c->args));
      }
    }
    end_group();
  }
}

static uint64_t V(int i) {
  return g_vec + 16u * (uint32_t)(i % NVEC);
}
/* a float argument as goalc passes one from a float register: its bits sign-extended (movsx,
   as the PS2's mfc1), which the typed calling convention relies on */
static uint64_t F(float f) {
  return (uint64_t)(int64_t)(int32_t)fbits(f);
}

static void vector_cases(void) {
  begin_group("vector-cross!", "vector-cross!");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-cross!");
    c->args[0] = g_out;
    c->args[1] = V(i);
    c->args[2] = V(i + 5);
  }
  end_group();
  begin_group("vector-normalize-copy!", "vector-normalize-copy!");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-normalize-copy!");
    c->args[0] = g_out + 16;
    c->args[1] = V(i);
    c->args[2] = F(0.5f + (float)i);
  }
  end_group();
  begin_group("vector-length", "vector-length");
  for (int i = 0; i < 8; i++) {
    add_case("vector-length")->args[0] = V(i);
  }
  end_group();
  begin_group("vector-vector-distance", "vector-vector-distance");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-vector-distance");
    c->args[0] = V(i);
    c->args[1] = V(i + 3);
  }
  end_group();
  begin_group("vector-lerp-clamp!", "vector-lerp-clamp!");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-lerp-clamp!");
    c->args[0] = g_out + 32;
    c->args[1] = V(i);
    c->args[2] = V(i + 7);
    c->args[3] = F(-0.25f + 0.2f * (float)i);
  }
  end_group();
  begin_group("vector-seek-3d-smooth!", "vector-seek-3d-smooth!");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-seek-3d-smooth!");
    c->args[0] = g_seek;
    c->args[1] = V(i);
    c->args[2] = F(0.75f);
    c->args[3] = F(0.25f);
  }
  end_group();
  begin_group("vector-cvt.w.s!", "vector-cvt.w.s!");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector-cvt.w.s!");
    c->args[0] = g_out + 48;
    c->args[1] = V(i);
  }
  end_group();
  begin_group("vector=", "vector=");
  for (int i = 0; i < 8; i++) {
    bench_case* c = add_case("vector=");
    c->args[0] = V(i);
    c->args[1] = V(i & 1 ? i : i + 1);
  }
  end_group();
  begin_group("rand-vu-sphere-point!", "rand-vu-sphere-point!");
  for (int i = 0; i < 4; i++) {
    bench_case* c = add_case("rand-vu-sphere-point!");
    c->args[0] = g_out;
    c->args[1] = F(1.0f + (float)i);
  }
  end_group();
  /* not timed: paths the cases above miss (found by llvm-spike.py's mutate step) */
  bench_case* c = add_case("vector="); /* w differs: still equal */
  c->args[0] = V(0);
  c->args[1] = g_wdiff;
  c = add_case("vector-normalize-copy!"); /* length 0: a copy */
  c->args[0] = g_out + 16;
  c->args[1] = g_zero;
  c->args[2] = F(2.0f);
  for (int i = 0; i < 4; i++) { /* max-step longer than the step */
    c = add_case("vector-seek-3d-smooth!");
    c->args[0] = g_seek;
    c->args[1] = V(i + 2);
    c->args[2] = F(100.0f);
    c->args[3] = F(0.5f);
  }
}

static void res_cases(void) {
  static const char* const modes[] = {"base", "interp", "exact"};
  static const float times[] = {-1.0f, 0.0f, 5.0f, 10.0f, 15.0f, 20.0f, 25.0f};
  begin_group("lookup-tag-idx", "(method 19 res-lump)");
  for (int t = 0; t <= NTAGNAMES; t++) {
    for (int m = 0; m < 3; m++) {
      for (int k = 0; k < 7; k++) {
        bench_case* c = add_case("(method 19 res-lump)");
        c->args[0] = g_lump;
        c->args[1] = sym(t < NTAGNAMES ? k_tags[t].name : "missing-name");
        c->args[2] = sym(modes[m]);
        c->args[3] = F(times[k]);
      }
    }
  }
  end_group();
  /* get-property-value: 128-bit default and return; integer interpolation (64-bit on int64) */
  begin_group("get-property-value", "(method 11 res-lump)");
  for (int t = 0; t < NTAGNAMES; t++) {
    for (int k = 0; k < 7; k++) {
      bench_case* c = add_case("(method 11 res-lump)");
      c->args[0] = g_lump;
      c->args[1] = sym(k_tags[t].name);
      c->args[2] = sym("interp");
      c->args[3] = F(times[k]);
      c->args[4] = sym("#f"); /* tag-addr */
      c->args[5] = g_buf;
      c->has_q = 1;
      c->q.d[0] = 0x1122334455667788ull;
      c->q.d[1] = 0x99aabbccddeeff00ull;
    }
  }
  end_group();
  begin_group("get-property-value-float", "(method 12 res-lump)");
  for (int t = 0; t < NTAGNAMES; t++) {
    for (int k = 0; k < 7; k += 2) {
      bench_case* c = add_case("(method 12 res-lump)");
      c->args[0] = g_lump;
      c->args[1] = sym(k_tags[t].name);
      c->args[2] = sym("interp");
      c->args[3] = F(times[k]);
      c->args[4] = F(-1.0f);
      c->args[5] = sym("#f");
      c->args[6] = g_buf + 64;
    }
  }
  end_group();
  /* get-property-data, interpolating floats and vectors into a buffer */
  begin_group("get-property-data", "(method 9 res-lump)");
  for (int t = 0; t < NTAGNAMES; t++) {
    for (int k = 1; k < 6; k++) {
      bench_case* c = add_case("(method 9 res-lump)");
      c->args[0] = g_lump;
      c->args[1] = sym(k_tags[t].name);
      c->args[2] = sym("interp");
      c->args[3] = F(times[k] + 2.5f);
      c->args[4] = 0;
      c->args[5] = g_buf + 192; /* tag-addr: gets the base tag */
      c->args[6] = g_buf + 128;
    }
  }
  end_group();
  begin_group("sort!", "(method 16 res-lump)");
  bench_case* c = add_case("(method 16 res-lump)");
  c->args[0] = g_lump;
  c->resort = 1;
  end_group();
  /* not timed: get-property-data of a name the lump doesn't have */
  c = add_case("(method 9 res-lump)");
  c->args[0] = g_lump;
  c->args[1] = sym("missing-name");
  c->args[2] = sym("interp");
  c->args[3] = F(5.0f);
  c->args[4] = 0;
  c->args[5] = g_buf + 192;
  c->args[6] = g_buf + 128;
}

/* ---- calls ---- */
typedef uint64_t (*f64_0)(void);
typedef uint64_t (*f64_1)(uint64_t);
typedef uint64_t (*f64_2)(uint64_t, uint64_t);
typedef uint64_t (*f64_3)(uint64_t, uint64_t, uint64_t);
typedef uint64_t (*f64_4)(uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*f64_5)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*f64_7)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint32_t (*f32_0)(void);
typedef uint32_t (*f32_1)(uint32_t);
typedef uint32_t (*f32_2)(uint32_t, uint32_t);
typedef uint32_t (*f32_3)(uint32_t, uint32_t, uint32_t);
typedef uint32_t (*f32_4)(uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint32_t (*f32_5)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint32_t (*f32_7)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
typedef uint64_t (*fq)(const uint64_t*, const g2c_q*, g2c_q*);

/* the result of a call: the GPR return, and the 128-bit one */
typedef struct {
  uint64_t r;
  g2c_q q;
} result;

static void prepare(variant* v, const bench_case* c) {
  if (c->resort) {
    memcpy(v->mem + g_tags, g_unsorted, sizeof(g_unsorted));
  }
}

static result call_case(variant* v, const g2c_func_entry* e, const bench_case* c) {
  result res;
  memset(&res, 0, sizeof(res));
  const uint64_t* a = c->args;
  prepare(v, c);
  if (e->fn_q) {
    res.r = ((fq)e->fn_q)(a, &c->q, &res.q);
    if (v->def->gpr32) {
      res.r &= 0xffffffffu;
    }
    return res;
  }
  if (!v->def->gpr32) {
    switch (e->nargs) {
      case 0:
        res.r = ((f64_0)e->fn)();
        break;
      case 1:
        res.r = ((f64_1)e->fn)(a[0]);
        break;
      case 2:
        res.r = ((f64_2)e->fn)(a[0], a[1]);
        break;
      case 3:
        res.r = ((f64_3)e->fn)(a[0], a[1], a[2]);
        break;
      case 4:
        res.r = ((f64_4)e->fn)(a[0], a[1], a[2], a[3]);
        break;
      case 5:
        res.r = ((f64_5)e->fn)(a[0], a[1], a[2], a[3], a[4]);
        break;
      case 7:
        res.r = ((f64_7)e->fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
        break;
      default:
        bench_log("ERROR %s: %d arguments", e->name, e->nargs);
        exit(1);
    }
  } else {
#define A(i) ((uint32_t)a[i])
    switch (e->nargs) {
      case 0:
        res.r = ((f32_0)e->fn)();
        break;
      case 1:
        res.r = ((f32_1)e->fn)(A(0));
        break;
      case 2:
        res.r = ((f32_2)e->fn)(A(0), A(1));
        break;
      case 3:
        res.r = ((f32_3)e->fn)(A(0), A(1), A(2));
        break;
      case 4:
        res.r = ((f32_4)e->fn)(A(0), A(1), A(2), A(3));
        break;
      case 5:
        res.r = ((f32_5)e->fn)(A(0), A(1), A(2), A(3), A(4));
        break;
      case 7:
        res.r = ((f32_7)e->fn)(A(0), A(1), A(2), A(3), A(4), A(5), A(6));
        break;
      default:
        bench_log("ERROR %s: %d arguments", e->name, e->nargs);
        exit(1);
    }
#undef A
  }
  return res;
}

/* FNV-1a over the GOAL memory the code can write (not the function objects) */
static uint64_t digest(variant* v) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (uint32_t i = SYM_BASE; i < FOBJ_BASE; i++) {
    h = (h ^ v->mem[i]) * 0x100000001b3ull;
  }
  return h;
}

static result g_results[BENCH_NVARIANTS][MAX_CASES];

/* the pairs that must agree: C and LLVM, LLVM and each narrowed LLVM */
#define NPAIRS 3
static const int k_pair[NPAIRS][2] = {{0, 1}, {1, 2}, {1, 3}};
static int g_mem_differ[NPAIRS]; /* cases after which the pair's memories differ */

/* the first address where variants a's and b's writable memory differs, or 0 when it doesn't */
static uint32_t mem_differs(int a, int b) {
  const uint8_t* x = g_v[a].mem;
  const uint8_t* y = g_v[b].mem;
  if (memcmp(x + SYM_BASE, y + SYM_BASE, FOBJ_BASE - SYM_BASE) == 0) {
    return 0;
  }
  uint32_t i = SYM_BASE;
  while (x[i] == y[i]) {
    i++;
  }
  return i;
}

/* every case in every variant, one case at a time, comparing each pair's memories after it */
static void run_cases(void) {
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    g_rand_counter[vi] = 0; /* math's reference starts pc-rand's sequence at 0 */
  }
#ifdef BENCH_TRACE
  for (int vi = 1; vi < BENCH_NVARIANTS; vi += 2) {
    for (uint32_t pg = SYM_BASE; pg < FOBJ_BASE; pg += 0x1000) {
      uint64_t h = 0xcbf29ce484222325ull;
      for (uint32_t i = pg; i < pg + 0x1000; i++) {
        h = (h ^ g_v[vi].mem[i]) * 0x100000001b3ull;
      }
      bench_log("page %s %x: %016llx", g_v[vi].def->name, pg, (unsigned long long)h);
    }
  }
#ifdef BENCH_TRACE_DUMP
  for (uint32_t i = BENCH_TRACE_DUMP; i < BENCH_TRACE_DUMP + 0x1000; i += 16) {
    const uint8_t* m = g_v[3].mem + i;
    bench_log("dump %x: %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x", i,
              m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], m[12],
              m[13], m[14], m[15]);
  }
#endif
#endif
  for (int i = 0; i < g_ncases; i++) {
    for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
      variant* v = &g_v[vi];
      g_cur = vi;
      g_results[vi][i] = call_case(v, find_fn(v, g_cases[i].fn), &g_cases[i]);
    }
#ifdef BENCH_TRACE
    /* to find where two machines part: diff this between their logs */
    bench_log("trace %d %s: %016llx %016llx", i, g_cases[i].fn, (unsigned long long)digest(&g_v[1]),
              (unsigned long long)digest(&g_v[3]));
#endif
    for (int p = 0; p < NPAIRS; p++) {
      int a = k_pair[p][0], b = k_pair[p][1];
      uint32_t at = mem_differs(a, b);
      if (at && g_mem_differ[p]++ < 10) {
        bench_log("  case %d %s: %s's memory differs from %s's at 0x%x (%02x, %02x)", i,
                  g_cases[i].fn, g_v[b].def->name, g_v[a].def->name, at, g_v[a].mem[at],
                  g_v[b].mem[at]);
      }
    }
  }
}

static void check_pair(int p, uint64_t da, uint64_t db) {
  int a = k_pair[p][0], b = k_pair[p][1];
  int differ = 0;
  for (int i = 0; i < g_ncases; i++) {
    result* x = &g_results[a][i];
    result* y = &g_results[b][i];
    if (x->r != y->r || memcmp(&x->q, &y->q, sizeof(g2c_q)) != 0) {
      if (differ < 10) {
        bench_log("  case %d %s: %s 0x%llx q %016llx%016llx, %s 0x%llx q %016llx%016llx", i,
                  g_cases[i].fn, g_v[a].def->name, (unsigned long long)x->r,
                  (unsigned long long)x->q.d[1], (unsigned long long)x->q.d[0], g_v[b].def->name,
                  (unsigned long long)y->r, (unsigned long long)y->q.d[1],
                  (unsigned long long)y->q.d[0]);
      }
      differ++;
    }
  }
  bench_log(
      "check: %s against %s: %d cases, %d return differently, memory differs after %d; final "
      "memory %s (%016llx %016llx)",
      g_v[b].def->name, g_v[a].def->name, g_ncases, differ, g_mem_differ[p],
      da == db ? "same" : "DIFFERS", (unsigned long long)da, (unsigned long long)db);
  if (differ || g_mem_differ[p] || da != db) {
    g_failures++;
  }
}

/* math's cases against goalc's results on the desktop (goalc-test's Goal2CTests.Math) */
static void check_math_reference(int vi) {
  int compared = 0, differ = 0;
  for (int i = 0; i < g_math_count; i++) {
    const bench_math_case* m = &bench_math_cases[i];
    if (!m->has_ref) {
      continue;
    }
    uint64_t got = g_results[vi][g_math_first + i].r;
    uint64_t want = (uint64_t)m->ref;
    if (strcmp(m->kind, "float") == 0) {
      got &= 0xffffffffu;
      want &= 0xffffffffu;
    } else if (strcmp(m->kind, "bool") == 0) {
      got = got == sym("#t") ? 1 : (got == sym("#f") ? 0 : got);
    }
    compared++;
    if (got != want) {
      if (differ < 10) {
        bench_log("  math case %d %s: goalc 0x%llx, %s 0x%llx", i, m->fn, (unsigned long long)want,
                  g_v[vi].def->name, (unsigned long long)got);
      }
      differ++;
    }
  }
  if (!compared) {
    bench_log("check: math against goalc: no reference (run goalc-test's Goal2CTests.Math)");
    return;
  }
  bench_log("check: math %s against goalc on the desktop: %d cases, %d differ", g_v[vi].def->name,
            compared, differ);
  if (differ) {
    g_failures++;
  }
}

/* Denormals, for information (not a check): NEON's float math (ARMv7's Advanced SIMD) always
   flushes them to zero, VFP's only with FPSCR.FZ set. LLVM does 128-bit float math with NEON; gcc
   doesn't (without -funsafe-math-optimizations), so goal2c's C does it lane by lane on VFP. */
static void denormal_probe(void) {
  for (int vi = 0; vi < 2; vi++) {
    variant* v = &g_v[vi];
    g_cur = vi;
    uint32_t in = alloc(v, 16, 16), out = alloc(v, 16, 16);
    for (int k = 0; k < 4; k++) {
      stf(v, in + 4u * (uint32_t)k, 1e-20f);
    }
    bench_case c;
    memset(&c, 0, sizeof(c));
    c.fn = "vector-float*!";
    c.args[0] = out;
    c.args[1] = in;
    c.args[2] = F(1e-20f);
    call_case(v, find_fn(v, c.fn), &c);
    uint32_t vec = ld32(v, out);
    memset(&c, 0, sizeof(c));
    c.fn = "lerp";
    c.args[0] = fbits(0.0f);
    c.args[1] = fbits(1e-20f);
    c.args[2] = F(1e-20f);
    uint32_t sc = (uint32_t)call_case(v, find_fn(v, c.fn), &c).r;
    bench_log(
        "denormals (1e-20 * 1e-20 = 1e-40 = 0x000116c2): %s vector-float*! 0x%08x, "
        "lerp 0x%08x",
        v->def->name, vec, sc);
  }
}

/* ---- timing ---- */
static volatile uint64_t g_sink;

/* ns per call of group g in variant vi, iters calls rotating through its cases */
static double time_group(int vi, const group* g, int iters) {
  variant* v = &g_v[vi];
  g_cur = vi;
  const g2c_func_entry* e = find_fn(v, g->fn);
  const bench_case* cs = &g_cases[g->first];
  int n = g->count, k = 0;
  uint64_t acc = 0;
  uint64_t t0 = bench_now_us();
#define LOOP(CALL)                  \
  for (int i = 0; i < iters; i++) { \
    const bench_case* c = &cs[k];   \
    const uint64_t* a = c->args;    \
    (void)a;                        \
    if (c->resort) {                \
      prepare(v, c);                \
    }                               \
    acc ^= (uint64_t)(CALL);        \
    if (++k == n) {                 \
      k = 0;                        \
    }                               \
  }
  if (e->fn_q) {
    fq f = (fq)e->fn_q;
    g2c_q qr;
    LOOP(f(a, &c->q, &qr));
  } else if (!v->def->gpr32) {
    switch (e->nargs) {
      case 0: {
        f64_0 f = (f64_0)e->fn;
        LOOP(f());
      } break;
      case 1: {
        f64_1 f = (f64_1)e->fn;
        LOOP(f(a[0]));
      } break;
      case 2: {
        f64_2 f = (f64_2)e->fn;
        LOOP(f(a[0], a[1]));
      } break;
      case 3: {
        f64_3 f = (f64_3)e->fn;
        LOOP(f(a[0], a[1], a[2]));
      } break;
      case 4: {
        f64_4 f = (f64_4)e->fn;
        LOOP(f(a[0], a[1], a[2], a[3]));
      } break;
      case 5: {
        f64_5 f = (f64_5)e->fn;
        LOOP(f(a[0], a[1], a[2], a[3], a[4]));
      } break;
      case 7: {
        f64_7 f = (f64_7)e->fn;
        LOOP(f(a[0], a[1], a[2], a[3], a[4], a[5], a[6]));
      } break;
      default:
        return -1;
    }
  } else {
#define A(i) ((uint32_t)a[i])
    switch (e->nargs) {
      case 0: {
        f32_0 f = (f32_0)e->fn;
        LOOP(f());
      } break;
      case 1: {
        f32_1 f = (f32_1)e->fn;
        LOOP(f(A(0)));
      } break;
      case 2: {
        f32_2 f = (f32_2)e->fn;
        LOOP(f(A(0), A(1)));
      } break;
      case 3: {
        f32_3 f = (f32_3)e->fn;
        LOOP(f(A(0), A(1), A(2)));
      } break;
      case 4: {
        f32_4 f = (f32_4)e->fn;
        LOOP(f(A(0), A(1), A(2), A(3)));
      } break;
      case 5: {
        f32_5 f = (f32_5)e->fn;
        LOOP(f(A(0), A(1), A(2), A(3), A(4)));
      } break;
      case 7: {
        f32_7 f = (f32_7)e->fn;
        LOOP(f(A(0), A(1), A(2), A(3), A(4), A(5), A(6)));
      } break;
      default:
        return -1;
    }
#undef A
  }
#undef LOOP
  uint64_t t1 = bench_now_us();
  g_sink = acc;
  return (double)(t1 - t0) * 1000.0 / iters;
}

static double median(double* x, int n, double* lo, double* hi) {
  for (int i = 1; i < n; i++) {
    double t = x[i];
    int j = i - 1;
    while (j >= 0 && x[j] > t) {
      x[j + 1] = x[j];
      j--;
    }
    x[j + 1] = t;
  }
  *lo = x[0];
  *hi = x[n - 1];
  return (n % 2) ? x[n / 2] : 0.5 * (x[n / 2 - 1] + x[n / 2]);
}

#define MAX_RUNS 7

static void timings(int quick) {
  const int runs = quick ? 3 : MAX_RUNS;
  const uint64_t target_us = quick ? 2000 : 20000;
  bench_log(
      "timing: ns per call, median of %d runs [min-max], variants alternated; "
      "at least %llu us per measurement",
      runs, (unsigned long long)target_us);
  bench_log("%-26s %20s %20s %7s %20s %7s %20s %7s", "function", "C", "LLVM", "LLVM/C",
            "LLVM narrow", "/LLVM", "LLVM typed", "/LLVM");
  double sum[BENCH_NVARIANTS] = {0};
  for (int gi = 0; gi < g_ngroups; gi++) {
    const group* g = &g_groups[gi];
    int iters = 64;
    while (iters < (1 << 22)) {
      uint64_t t0 = bench_now_us();
      time_group(0, g, iters);
      if (bench_now_us() - t0 >= target_us) {
        break;
      }
      iters *= 2;
    }
    double t[BENCH_NVARIANTS][MAX_RUNS];
    for (int r = 0; r < runs; r++) {
      for (int j = 0; j < BENCH_NVARIANTS; j++) {
        int vi = (r % 2) ? BENCH_NVARIANTS - 1 - j : j;
        t[vi][r] = time_group(vi, g, iters);
      }
    }
    double m[BENCH_NVARIANTS], lo[BENCH_NVARIANTS], hi[BENCH_NVARIANTS];
    char cell[BENCH_NVARIANTS][40];
    for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
      m[vi] = median(t[vi], runs, &lo[vi], &hi[vi]);
      sum[vi] += m[vi];
      snprintf(cell[vi], sizeof(cell[vi]), "%.1f [%.1f-%.1f]", m[vi], lo[vi], hi[vi]);
    }
    bench_log("%-26s %20s %20s %7.2f %20s %7.2f %20s %7.2f", g->label, cell[0], cell[1],
              m[0] > 0 ? m[1] / m[0] : 0.0, cell[2], m[1] > 0 ? m[2] / m[1] : 0.0, cell[3],
              m[1] > 0 ? m[3] / m[1] : 0.0);
  }
  bench_log("%-26s %20.1f %20.1f %7.2f %20.1f %7.2f %20.1f %7.2f", "TOTAL (medians)", sum[0],
            sum[1], sum[1] / sum[0], sum[2], sum[2] / sum[1], sum[3], sum[3] / sum[1]);
  bench_log("narrowed against 64-bit LLVM: %.2f, with typed calls %.2f (total time ratio)",
            sum[2] / sum[1], sum[3] / sum[1]);
}

static void sizes(void) {
#ifdef HAVE_SIZES
  bench_log("code size: bytes of code in each file (%s)", BENCH_SIZES_METHOD);
  bench_log("%-10s %10s %10s %7s %12s %7s %12s %7s", "file", "C", "LLVM", "LLVM/C", "LLVM narrow",
            "/LLVM", "LLVM typed", "/LLVM");
  unsigned tot[4] = {0, 0, 0, 0};
  for (int i = 0; i < BENCH_NSIZES; i++) {
    const unsigned* s = bench_sizes[i].bytes;
    for (int k = 0; k < 4; k++) {
      tot[k] += s[k];
    }
    bench_log("%-10s %10u %10u %7.2f %12u %7.2f %12u %7.2f", bench_sizes[i].file, s[0], s[1],
              (double)s[1] / s[0], s[2], (double)s[2] / s[1], s[3], (double)s[3] / s[1]);
  }
  bench_log("%-10s %10u %10u %7.2f %12u %7.2f %12u %7.2f", "total", tot[0], tot[1],
            (double)tot[1] / tot[0], tot[2], (double)tot[2] / tot[1], tot[3],
            (double)tot[3] / tot[1]);
#else
  bench_log("code size: not measured in this build");
#endif
}

int bench_run(int quick) {
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    g_v[vi].def = &bench_variant_defs[vi];
  }
  /* 1) every name any variant links, then the bench's own, in order */
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    for (int f = 0; f < BENCH_NFILES; f++) {
      g_v[vi].def->files[f]->link();
    }
  }
  for (size_t i = 0; i < sizeof(k_extra_names) / sizeof(k_extra_names[0]); i++) {
    add_name(k_extra_names[i]);
  }
  for (int i = 0; i < NTYPES; i++) {
    add_name(k_types[i].name);
  }
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    for (int f = 0; f < BENCH_NFILES; f++) {
      for (const g2c_func_entry* e = g_v[vi].def->files[f]->funcs; e->name; e++) {
        if (e->name[0] != '(') {
          add_name(e->name);
        }
      }
    }
  }
  qsort(g_names, (size_t)g_nnames, SYM_NAME, cmp_names);
  g_collect = 0;

  /* 2) each variant: memory, link, types, functions, data */
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    variant* v = &g_v[vi];
    setup_memory(v);
    for (int f = 0; f < BENCH_NFILES; f++) {
      v->def->files[f]->link();
    }
    setup_types_and_functions(v);
    setup_data(v);
    int nfn = 0;
    for (int f = 0; f < BENCH_NFILES; f++) {
      for (const g2c_func_entry* e = v->def->files[f]->funcs; e->name; e++) {
        nfn++;
      }
    }
    bench_log("%s: %d functions from %d files", v->def->name, nfn, BENCH_NFILES);
  }
  /* the variants' function tables must agree (names and arities) */
  for (int vi = 1; vi < BENCH_NVARIANTS; vi++) {
    for (int f = 0; f < BENCH_NFILES; f++) {
      const g2c_func_entry* a = g_v[0].def->files[f]->funcs;
      const g2c_func_entry* b = g_v[vi].def->files[f]->funcs;
      for (; a->name && b->name; a++, b++) {
        if (strcmp(a->name, b->name) != 0 || a->nargs != b->nargs) {
          bench_log("ERROR %s's table differs at %s", g_v[vi].def->name, a->name);
          g_failures++;
          break;
        }
      }
      if ((a->name == NULL) != (b->name == NULL)) {
        bench_log("ERROR %s's table of %s has another length", g_v[vi].def->name,
                  g_v[0].def->files[f]->obj_name);
        g_failures++;
      }
    }
  }

  /* 3) cases */
  math_cases();
  vector_cases();
  res_cases();
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    /* sort! first, as the game's lumps are sorted */
    g_cur = vi;
    bench_case sort = {0};
    sort.fn = "(method 16 res-lump)";
    sort.args[0] = g_lump;
    sort.resort = 1;
    call_case(&g_v[vi], find_fn(&g_v[vi], sort.fn), &sort);
  }
  run_cases();
  uint64_t dig[BENCH_NVARIANTS];
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    dig[vi] = digest(&g_v[vi]);
  }
  bench_log("cases: %d (math %d), in %d timed groups", g_ncases, g_math_count, g_ngroups);
  /* the functions the cases call, once each (llvm-spike.py's mutate step reads this) */
  char called[4096];
  size_t len = 0;
  called[0] = 0;
  for (int i = 0; i < g_ncases; i++) {
    int seen = 0;
    for (int j = 0; j < i && !seen; j++) {
      seen = strcmp(g_cases[j].fn, g_cases[i].fn) == 0;
    }
    size_t n = strlen(g_cases[i].fn);
    if (!seen && len + n + 2 < sizeof(called)) {
      memcpy(called + len, g_cases[i].fn, n);
      len += n;
      called[len++] = ';';
      called[len] = 0;
    }
  }
  bench_log("called: %s", called);
  for (int p = 0; p < NPAIRS; p++) {
    check_pair(p, dig[k_pair[p][0]], dig[k_pair[p][1]]);
  }
  for (int vi = 0; vi < BENCH_NVARIANTS; vi++) {
    check_math_reference(vi);
  }
  if (g_traps) {
    bench_log("ERROR %d calls to undefined functions", g_traps);
    g_failures++;
  }
  bench_log(
      "digests: C %016llx, LLVM typed %016llx (to compare with another machine's; the desktop's "
      "bench --fz flushes denormals as Vita3K does)",
      (unsigned long long)dig[0], (unsigned long long)dig[3]);

  denormal_probe();

  /* 4) timings and sizes */
  sizes();
  if (quick < 2) {
    timings(quick);
  }
  if (g_traps) {
    bench_log("ERROR %d calls to undefined functions while timing", g_traps);
    g_failures++;
  }
  bench_log("RESULT: %s (%d failed checks)", g_failures ? "FAIL" : "OK", g_failures);
  return g_failures ? 1 : 0;
}
