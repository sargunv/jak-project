/*!
 * @file vita_platform.cpp
 * The PS Vita's side of the runtime: memory budgets, GOAL memory and paths.
 */

#include "vita_platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <malloc.h>
#include <new>
#include <reent.h>
#include <string>
#include <thread>

#include "common/log/log.h"

#include "game/vita/vita_commands.h"
#include "game/vita/vita_kernel.h"
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

// the bucket renderer running (OpenGLRenderer.cpp), for the heap growth log; weak, as the runtime
// can be built without the renderer
extern std::string g_current_renderer __attribute__((weak));

// newlib's heap (malloc, new) is a fixed block taken at startup. The app runs in extended memory
// mode (ATTRIBUTE2 = 12 in param.sfo, 365 MB in Vita3K): GOAL memory is its own block, and the
// rest of the C++ runtime (IOP memory, sound banks, file buffers) comes from this heap.
#ifndef OG_VITA_GAME
#define OG_VITA_GAME "jak1"  // the game this runtime runs (game/CMakeLists.txt)
#endif

extern "C" {
#ifdef OG_VITA_NO_RENDERER
int _newlib_heap_size_user = 160 * 1024 * 1024;
#else
// and the renderer: its CPU side, the levels, and what doesn't fit in vitaGL's pools
// (game/vita/vita_display.cpp). GOAL memory is 64 MB on the Vita (common/goal_constants.h).
// 280 MB leaves 13 MB of main memory free: two levels and the one loading next to them, as the
// intro has village1, misty and then beach or training, didn't fit in 256 (docs/vita/ROADMAP.md).
// Jak 2 and 3 give 64 MB of it to vitaGL's own main memory pool instead (vita_display.cpp): what
// doesn't fit in video memory then stays out of newlib's heap, where its long-lived blocks among
// the loader's short-lived ones left Jak 2's title with 100 MB free in pieces under 1 MB. Each
// game gives the level heap (below) part of it, and Jak 1 vitaGL's bigger pool (vita_display.cpp).
int _newlib_heap_size_user =
    (OG_VITA_GAME[3] != '1'
         ? OG_VITA_JAK2_MAIN_MB - OG_VITA_JAK2_LEVEL_HEAP_MB
         : OG_VITA_JAK1_MAIN_MB - OG_VITA_LEVEL_HEAP_MB - OG_VITA_JAK1_GL_EXTRA_MB) *
    1024 * 1024;
#endif
// std::thread's default stack: the EE thread runs the C++ kernel, and the IOP and sound threads
// are deep C++ too. GOAL code itself runs on stacks in GOAL memory.
unsigned int _pthread_stack_default_user = 1024 * 1024;
// the main thread only waits for the others
unsigned int sceUserMainThreadStackSize = 1024 * 1024;
}

namespace iop {
std::string vita_describe_iop();
}

// OG_VITA_BIG_ALLOCS=<KB> (env.txt): every allocation of at least that many KB is noted (the link
// wraps malloc, memalign and operator new) and the heartbeat logs it with its caller, as an offset
// from vita::free_main_memory for arm-vita-eabi-addr2line (docs/vita/README.md). Off by default.
namespace {
struct BigAlloc {
  u32 size;
  const void* caller;
  const void* ptr;
};
constexpr u32 kBigAllocs = 2048;
BigAlloc g_big[kBigAllocs];
std::atomic<u32> g_big_threshold{0};
std::atomic<u32> g_big_count{0};
u32 g_big_logged = 0;

// The heap's growth: newlib's malloc asks _sbrk_r for more of the heap when no free block fits
// (the link wraps it), past the largest it has been. The allocation that made it grow is noted with
// its caller, and the heartbeat logs it: an arena that keeps growing while the bytes in use don't
// is fragmentation, which ended a long session in an abort (docs/vita/ROADMAP.md, Next).
// Allocations inside newlib (stdio) don't go through the wrapped malloc, so their growth is put on
// the next allocation that does.
std::atomic<u32> g_sbrk_grew{0};  // bytes since the last allocation looked at
struct Growth {
  u32 grew, size;
  const void* caller;
  SceUID thread;
  char renderer[16];  // the bucket renderer running when it grew (the renderer's thread)
};
constexpr u32 kGrowths = 1024;
Growth g_growth[kGrowths];
std::atomic<u32> g_growth_count{0};
u32 g_growth_logged = 0;

void note_growth(size_t size, const void* caller) {
  u32 grew = g_sbrk_grew.load(std::memory_order_relaxed);
  // growths of a page or a few at a time (small allocations) add up until one is worth a line
  if (grew < 256 * 1024 || !g_sbrk_grew.compare_exchange_strong(grew, 0)) {
    return;
  }
  u32 i = g_growth_count.fetch_add(1);
  Growth& g = g_growth[i % kGrowths];
  g = {grew, (u32)size, caller, sceKernelGetThreadId(), {}};
  // its name is short, so in the string's own storage: a stale read is garbage, not a fault
  if (&g_current_renderer) {
    strncpy(g.renderer, g_current_renderer.c_str(), sizeof(g.renderer) - 1);
  }
}

void note_big(size_t size, const void* caller, const void* ptr) {
  note_growth(size, caller);
  u32 t = g_big_threshold.load(std::memory_order_relaxed);
  if (t == 0 || size < t) {
    return;
  }
  u32 i = g_big_count.fetch_add(1);
  if (i < kBigAllocs) {
    g_big[i] = {(u32)size, caller, ptr};
  }
}
}  // namespace

// OG_VITA_HEAP_MAP=<heartbeats> (env.txt): every that many heartbeats, boot.log maps newlib's
// heap: its free blocks by size, what is in use by caller, and the callers of the blocks right
// after a free block of 64 KB or more, which keep it from joining the free memory past them. The
// link wraps newlib's allocation functions (every allocation, stdio's too) to note each block's
// caller in a table outside the heap, and its free to drop the block. The table is an open
// addressing hash table of the live blocks (linear probing, 512 K entries for some 50 K blocks):
// an earlier version kept the latest allocation per slot, so the many short-lived blocks pushed
// out the long-lived ones' callers and a long session's map had 60 MB with no known caller.
// Off by default (docs/vita/README.md).
namespace {
struct Owner {
  u32 ptr, caller;
};
constexpr u32 kOwnerBits = 19;
constexpr u32 kOwnerMask = (1u << kOwnerBits) - 1;
Owner* g_owners = nullptr;
u32 g_heap_map_every = 0;
u32 g_owner_full = 0;  // blocks not noted: no free entry near their slot
std::atomic_flag g_owner_lock = ATOMIC_FLAG_INIT;

struct OwnerLock {
  OwnerLock() {
    while (g_owner_lock.test_and_set(std::memory_order_acquire)) {
    }
  }
  ~OwnerLock() { g_owner_lock.clear(std::memory_order_release); }
};

inline u32 owner_slot(u32 p) {
  return (p >> 3) * 2654435761u >> (32 - kOwnerBits);
}
void set_owner(const void* p, const void* caller) {
  if (!g_owners || !p) {
    return;
  }
  const u32 key = (u32)(uintptr_t)p;
  OwnerLock l;
  for (u32 i = owner_slot(key), n = 0; n < 256; i = (i + 1) & kOwnerMask, n++) {
    if (g_owners[i].ptr == key || g_owners[i].ptr == 0) {
      g_owners[i] = {key, (u32)(uintptr_t)caller};
      return;
    }
  }
  g_owner_full++;
}
// before the block is freed: once it is, another thread can get the same address
void drop_owner(const void* p) {
  if (!g_owners || !p) {
    return;
  }
  const u32 key = (u32)(uintptr_t)p;
  OwnerLock l;
  u32 i = owner_slot(key);
  while (g_owners[i].ptr != key) {
    if (g_owners[i].ptr == 0) {
      return;
    }
    i = (i + 1) & kOwnerMask;
  }
  // backward shift: move up each later entry of the run that may sit at or before the hole
  for (u32 j = (i + 1) & kOwnerMask; g_owners[j].ptr != 0; j = (j + 1) & kOwnerMask) {
    const u32 home = owner_slot(g_owners[j].ptr);
    const bool movable = i <= j ? (home <= i || home > j) : (home <= i && home > j);
    if (movable) {
      g_owners[i] = g_owners[j];
      i = j;
    }
  }
  g_owners[i] = {0, 0};
}
u32 owner_of(const void* p) {
  const u32 key = (u32)(uintptr_t)p;
  OwnerLock l;
  for (u32 i = owner_slot(key); g_owners[i].ptr != 0; i = (i + 1) & kOwnerMask) {
    if (g_owners[i].ptr == key) {
      return g_owners[i].caller;
    }
  }
  return 0;
}
}  // namespace

extern "C" {
// newlib's malloc (dlmalloc 2.6): where the heap starts, and its bins, of which the third entry is
// the top chunk
extern char* __malloc_sbrk_base;
extern void* __malloc_av_[];
void __malloc_lock(struct _reent*);
void __malloc_unlock(struct _reent*);
void* __real__malloc_r(struct _reent* r, size_t size);
void* __real__realloc_r(struct _reent* r, void* p, size_t size);
void* __real__calloc_r(struct _reent* r, size_t n, size_t size);
void* __real__memalign_r(struct _reent* r, size_t align, size_t size);
void __real__free_r(struct _reent* r, void* p);
}

// The level heap (Jak 1): what the renderer's loader thread allocates while it reads a level (the
// level's data, which stays until the level is unloaded) comes from a block of its own, not from
// newlib's heap. In newlib's heap, levels coming and going left holes that the renderer's and the
// game's small long-lived blocks then landed in, and in long sessions its free memory ended in
// pieces under 1 MB until an allocation of a few MB failed (docs/vita/ROADMAP.md, Next 5). Here
// only levels share the block. When it's full the loader falls back to newlib's heap. A block is
// freed into the heap it came from, whichever thread frees it.
namespace {
#if defined(OG_VITA_NO_RENDERER)
constexpr u32 kLevelHeap = 0;
#else
constexpr u32 kLevelHeap =
    (OG_VITA_GAME[3] == '1' ? OG_VITA_LEVEL_HEAP_MB : OG_VITA_JAK2_LEVEL_HEAP_MB) * 1024 * 1024;
#endif
SceClibMspace g_level_heap = nullptr;
char* g_level_lo = nullptr;
char* g_level_hi = nullptr;
// the loader thread, by its TLS pointer (TPIDRURO: one instruction, where sceKernelGetThreadId is
// a call into the kernel library for every allocation)
std::atomic<u32> g_level_thread{0};
inline u32 thread_tls() {
  u32 v;
  asm volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(v));
  return v;
}
// Another thread whose allocations go to the level heap for a while (vita::LevelAllocations: the
// renderer's thread while it sets up a level's draws), by its TLS pointer, and how deep it is.
std::atomic<u32> g_scope_thread{0};
u32 g_scope_depth = 0;
// set by the loader thread (and the scope's) around newlib functions that work on newlib's chunks
// themselves; one each, as both threads can be in such a function at once
bool g_level_bypass = false;
bool g_scope_bypass = false;
SceKernelLwMutexWork g_level_lock;
u32 g_level_fallbacks = 0;
u64 g_level_fallback_bytes = 0;
u64 g_level_in_use = 0, g_level_peak = 0;  // (the mspace's own stats are zero in Vita3K)
// the biggest allocation that fell back, and its caller (for the heartbeat): malloc's and new's
// wrappers note their caller in g_outer_caller first (racy between threads: a hint)
u32 g_level_fallback_max = 0;
const void* g_level_fallback_caller = nullptr;
const void* volatile g_outer_caller = nullptr;

inline bool in_level_heap(const void* p) {
  return (const char*)p >= g_level_lo && (const char*)p < g_level_hi;
}
//! The calling thread's bypass flag if its allocations go to the level heap, else null.
inline bool* level_thread_bypass() {
  const u32 tls = thread_tls();
  if (tls == g_level_thread.load(std::memory_order_relaxed) && tls) {
    return &g_level_bypass;
  }
  if (tls == g_scope_thread.load(std::memory_order_relaxed) && tls) {
    return &g_scope_bypass;
  }
  return nullptr;
}
inline bool for_level_heap() {
  if (!g_level_heap) {
    return false;
  }
  const bool* bypass = level_thread_bypass();
  return bypass && !*bypass;
}
struct LevelLock {
  LevelLock() { sceKernelLockLwMutex(&g_level_lock, 1, nullptr); }
  ~LevelLock() { sceKernelUnlockLwMutex(&g_level_lock, 1); }
};
// Each block starts with its size, 8 bytes before what malloc returns (keeping newlib's 8-byte
// alignment): Vita3K doesn't implement the mspace's usable size or stats.
constexpr size_t kLevelHeader = 8;
inline size_t level_size(void* p) {
  return *(u32*)((char*)p - kLevelHeader);
}
void* level_alloc(size_t size, bool zero, const void* caller) {
  void* raw;
  {
    LevelLock l;
    raw = zero ? sceClibMspaceCalloc(g_level_heap, 1, size + kLevelHeader)
               : sceClibMspaceMalloc(g_level_heap, size + kLevelHeader);
    if (raw) {
      g_level_in_use += size;
      g_level_peak = std::max(g_level_peak, g_level_in_use);
    } else {
      g_level_fallbacks++;
      g_level_fallback_bytes += size;
      if (size > g_level_fallback_max) {
        g_level_fallback_max = (u32)size;
        g_level_fallback_caller = g_outer_caller ? g_outer_caller : caller;
      }
    }
  }
  if (!raw) {
    return nullptr;
  }
  *(u32*)raw = (u32)size;
  return (char*)raw + kLevelHeader;
}
void level_free(void* p) {
  LevelLock l;
  g_level_in_use -= std::min<u64>(level_size(p), g_level_in_use);
  sceClibMspaceFree(g_level_heap, (char*)p - kLevelHeader);
}
// nullptr when the heap is full (p is then still allocated)
void* level_realloc(void* p, size_t size) {
  LevelLock l;
  const size_t old = level_size(p);
  void* raw = sceClibMspaceRealloc(g_level_heap, (char*)p - kLevelHeader, size + kLevelHeader);
  if (!raw) {
    return nullptr;
  }
  g_level_in_use += size;
  g_level_in_use -= std::min<u64>(old, g_level_in_use);
  g_level_peak = std::max(g_level_peak, g_level_in_use);
  *(u32*)raw = (u32)size;
  return (char*)raw + kLevelHeader;
}

__attribute__((constructor(102))) void create_level_heap() {
  if (!kLevelHeap) {
    return;
  }
  SceUID block =
      sceKernelAllocMemBlock("level-heap", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, kLevelHeap, nullptr);
  void* base = nullptr;
  if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0) {
    return;  // (logged by vita::level_heap_stats)
  }
  sceKernelCreateLwMutex(&g_level_lock, "level-heap", 0, 0, nullptr);
  g_level_heap = sceClibMspaceCreate(base, kLevelHeap);
  if (g_level_heap) {
    g_level_lo = (char*)base;
    g_level_hi = (char*)base + kLevelHeap;
  }
}
}  // namespace

extern "C" {
void* __wrap__malloc_r(struct _reent* r, size_t size) {
  void* p = for_level_heap() ? level_alloc(size, false, __builtin_return_address(0)) : nullptr;
  if (!p) {
    p = __real__malloc_r(r, size);
  }
  set_owner(p, __builtin_return_address(0));
  return p;
}
void __wrap__free_r(struct _reent* r, void* p) {
  drop_owner(p);
  if (in_level_heap(p)) {
    level_free(p);
  } else {
    __real__free_r(r, p);
  }
}
void* __wrap__realloc_r(struct _reent* r, void* old, size_t size) {
  void* p;
  drop_owner(old);  // (noted again below if it stays)
  if (in_level_heap(old)) {
    p = level_realloc(old, size);
    if (!p && size) {
      // the level heap is full: into newlib's heap
      if ((p = __real__malloc_r(r, size))) {
        memcpy(p, old, std::min(level_size(old), size));
        level_free(old);
      }
    }
  } else if (!old && for_level_heap()) {
    p = level_alloc(size, false, __builtin_return_address(0));
    if (!p) {
      p = __real__malloc_r(r, size);
    }
  } else {
    // newlib's realloc of its own block (its _malloc_r is wrapped, so keep it in newlib's heap)
    bool* bypass = level_thread_bypass();
    const bool was = bypass && *bypass;
    if (bypass) {
      *bypass = true;
    }
    p = __real__realloc_r(r, old, size);
    if (bypass) {
      *bypass = was;
    }
  }
  // a failed realloc keeps the old block (a realloc to size 0 frees it)
  set_owner(p ? p : size ? old : nullptr, __builtin_return_address(0));
  return p;
}
void* __wrap__calloc_r(struct _reent* r, size_t n, size_t size) {
  if (for_level_heap() && (n == 0 || size <= 0xffffffffu / n)) {
    if (void* p = level_alloc(n * size, true, __builtin_return_address(0))) {
      return p;
    }
    // newlib's calloc clears the block by its chunk header: keep its malloc in newlib's heap
    bool* bypass = level_thread_bypass();
    *bypass = true;
    void* p = __real__calloc_r(r, n, size);
    *bypass = false;
    set_owner(p, __builtin_return_address(0));
    return p;
  }
  void* p = __real__calloc_r(r, n, size);
  set_owner(p, __builtin_return_address(0));
  return p;
}
void* __wrap__memalign_r(struct _reent* r, size_t align, size_t size) {
  // newlib's memalign splits the block its malloc returns by its chunk headers
  void* p;
  if (for_level_heap()) {
    bool* bypass = level_thread_bypass();
    *bypass = true;
    p = __real__memalign_r(r, align, size);
    *bypass = false;
  } else {
    p = __real__memalign_r(r, align, size);
  }
  // the block its malloc noted starts before the aligned one: note this one (the wrappers of
  // memalign, aligned_alloc, posix_memalign and aligned new note their callers over it)
  set_owner(p, __builtin_return_address(0));
  return p;
}
}

namespace vita {
void use_level_heap() {
  g_level_thread = thread_tls();
  void* probe = malloc(1024);
  console("[vita] level heap for thread %x (TLS %x, then %x, a malloc %s): %s",
          (unsigned)sceKernelGetThreadId(), (unsigned)g_level_thread.load(), thread_tls(),
          in_level_heap(probe) ? "in it" : "not in it", level_heap_stats().c_str());
  free(probe);
}

LevelAllocations::LevelAllocations() {
  if (!g_level_heap) {
    return;
  }
  const u32 tls = thread_tls();
  if (g_scope_depth++ == 0) {
    g_scope_thread = tls;
  }
}
LevelAllocations::~LevelAllocations() {
  if (g_level_heap && --g_scope_depth == 0) {
    g_scope_thread = 0;
  }
}

std::string level_heap_stats() {
  if (!kLevelHeap) {
    return "";
  }
  if (!g_level_heap) {
    return fmt::format("level heap: couldn't get {} MB", kLevelHeap >> 20);
  }
  u64 in_use, peak, fallback_bytes;
  u32 fallbacks, fallback_max;
  const void* fallback_caller;
  {
    LevelLock l;
    in_use = g_level_in_use;
    peak = g_level_peak;
    fallbacks = g_level_fallbacks;
    fallback_bytes = g_level_fallback_bytes;
    fallback_max = g_level_fallback_max;
    fallback_caller = g_level_fallback_caller;
  }
  std::string out =
      fmt::format("level heap {} MB used of {} (peak {}), {} allocations ({} MB) fell back",
                  in_use >> 20, kLevelHeap >> 20, peak >> 20, fallbacks, fallback_bytes >> 20);
  if (fallbacks) {
    out += fmt::format(" (biggest {} KB, from free_main_memory{:+d})", fallback_max >> 10,
                       (int)((intptr_t)fallback_caller - (intptr_t)&free_main_memory));
  }
  return out;
}
}  // namespace vita

namespace {
struct CallerTotal {
  u32 caller, count, bytes;
};
constexpr u32 kCallerTotals = 1024;
// filled with the heap's lock held, which rules out allocating
CallerTotal g_in_use[kCallerTotals], g_pins[kCallerTotals];

void add_caller(CallerTotal* table, u32 caller, u32 bytes) {
  for (u32 i = (caller >> 2) % kCallerTotals, n = 0; n < kCallerTotals;
       i = (i + 1) % kCallerTotals, n++) {
    if (table[i].count == 0 || table[i].caller == caller) {
      table[i].caller = caller;
      table[i].count++;
      table[i].bytes += bytes;
      return;
    }
  }
}

void log_top(const char* what, CallerTotal* table, int n) {
  std::sort(table, table + kCallerTotals,
            [](const CallerTotal& a, const CallerTotal& b) { return a.bytes > b.bytes; });
  for (int i = 0; i < n && table[i].count; i++) {
    vita::console(
        "[vita] heap map: %s %u KB in %u from free_main_memory%+d", what, table[i].bytes >> 10,
        table[i].count,
        table[i].caller ? (int)((intptr_t)table[i].caller - (intptr_t)&vita::free_main_memory) : 0);
  }
}
}  // namespace

namespace vita {
void log_heap_map(const char* when) {
  if (!g_owners) {
    return;
  }
  memset(g_in_use, 0, sizeof(g_in_use));
  memset(g_pins, 0, sizeof(g_pins));
  constexpr u32 kKB = 1024;
  u32 free_bytes[4] = {}, free_count[4] = {};  // < 4 KB, < 64 KB, < 1 MB, larger
  u32 in_use = 0, in_use_count = 0, largest = 0, top_size = 0, chunks = 0;
  bool reached_top = false;
  __malloc_lock(_REENT);
  char* base = __malloc_sbrk_base;
  char* top = (char*)__malloc_av_[2];
  if (base != (char*)-1 && top) {
    // the first chunk's user memory (8 bytes past the chunk) is 8-aligned
    char* p = base;
    if (u32 mis = ((uintptr_t)p + 8) & 7) {
      p += 8 - mis;
    }
    u32 prev_free = 0;
    while (p < top) {
      u32 size = *(u32*)(p + 4) & ~3u;
      char* next = p + size;
      if (size < 16 || next > top) {
        break;
      }
      chunks++;
      if (*(u32*)(next + 4) & 1) {  // the next chunk's PREV_INUSE
        in_use += size;
        in_use_count++;
        u32 caller = owner_of(p + 8);
        add_caller(g_in_use, caller, size);
        if (prev_free >= 64 * kKB) {
          add_caller(g_pins, caller, size);
        }
        prev_free = 0;
      } else {
        int k = size < 4 * kKB ? 0 : size < 64 * kKB ? 1 : size < 1024 * kKB ? 2 : 3;
        free_bytes[k] += size;
        free_count[k]++;
        largest = std::max(largest, size);
        prev_free = size;
      }
      p = next;
    }
    reached_top = p == top;
    top_size = *(u32*)(top + 4) & ~3u;
  }
  __malloc_unlock(_REENT);
  console(
      "[vita] heap map (%s): %u chunks%s, in use %u MB in %u, free %u KB in %u under 4 KB, %u KB "
      "in "
      "%u under 64 KB, %u KB in %u under 1 MB, %u KB in %u larger; largest free %u KB, top %u KB",
      when, chunks, reached_top ? "" : " (walk stopped short of the top)", in_use >> 20,
      in_use_count, free_bytes[0] / kKB, free_count[0], free_bytes[1] / kKB, free_count[1],
      free_bytes[2] / kKB, free_count[2], free_bytes[3] / kKB, free_count[3], largest / kKB,
      top_size / kKB);
  if (g_owner_full) {
    console("[vita] heap map: %u blocks weren't noted (the owner table was full around them)",
            g_owner_full);
  }
  log_top("in use", g_in_use, 16);
  log_top("after a free block of 64 KB+", g_pins, 16);
}
}  // namespace vita

namespace {
void start_heap_map(u32 every) {
  g_heap_map_every = every;
  if (g_owners) {
    return;  // started before main (heap_map_before_main)
  }
  constexpr u32 bytes = sizeof(Owner) << kOwnerBits;
  SceUID block =
      sceKernelAllocMemBlock("heap-owners", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, bytes, nullptr);
  void* base = nullptr;
  if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0) {
    vita::console("[vita] no memory for the heap map's table: 0x%08x", (unsigned)block);
    return;
  }
  memset(base, 0, bytes);
  g_owners = (Owner*)base;
}

// The heap map from the first static constructor on, so that it knows the callers of what's
// allocated before main (about 30 K blocks, 32 MB): when env.txt or emulator-env.txt has
// OG_VITA_HEAP_MAP, read here with the kernel's file calls (runtime_args reads them again)
__attribute__((constructor(101))) void heap_map_before_main() {
  for (const char* name : {"ux0:data/opengoal/env.txt", "ux0:data/opengoal/emulator-env.txt"}) {
    SceUID fd = sceIoOpen(name, SCE_O_RDONLY, 0);
    if (fd < 0) {
      continue;
    }
    char buf[2048];
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    buf[n > 0 ? n : 0] = 0;
    if (const char* v = strstr(buf, "OG_VITA_HEAP_MAP=")) {
      start_heap_map((u32)std::max(1, atoi(v + strlen("OG_VITA_HEAP_MAP="))));
      return;
    }
  }
}
}  // namespace

extern "C" {
void* __real__sbrk_r(struct _reent* r, ptrdiff_t incr);
void* __wrap__sbrk_r(struct _reent* r, ptrdiff_t incr) {
  void* p = __real__sbrk_r(r, incr);
  if (p == (void*)-1) {
    return p;
  }
  // only growth past the arena's largest size so far counts: free trims the heap's top and the
  // next big allocation grows it back, thousands of times a minute with per-frame buffers
  static ptrdiff_t size = 0, largest = 0;  // malloc holds its lock around this
  size += incr;
  if (size > largest) {
    g_sbrk_grew.fetch_add((u32)(size - largest), std::memory_order_relaxed);
    largest = size;
  }
  return p;
}
void* __real_malloc(size_t size);
void* __real_memalign(size_t align, size_t size);
void* __real__Znwj(size_t size);
void* __real__Znaj(size_t size);
void* __wrap_malloc(size_t size) {
  g_outer_caller = __builtin_return_address(0);
  void* p = __real_malloc(size);
  g_outer_caller = nullptr;
  set_owner(p, __builtin_return_address(0));
  note_big(size, __builtin_return_address(0), p);
  return p;
}
void* __wrap_memalign(size_t align, size_t size) {
  void* p = __real_memalign(align, size);
  set_owner(p, __builtin_return_address(0));
  note_big(size, __builtin_return_address(0), p);
  return p;
}
// A new that's about to throw std::bad_alloc is logged first: its size and its caller (as an offset
// from vita::free_main_memory, for arm-vita-eabi-addr2line) and the largest block newlib's heap
// has left. libstdc++'s new is malloc, so this tries malloc and lets the real new throw.
static void* new_or_log(size_t size, const void* caller, void* (*real_new)(size_t)) {
  g_outer_caller = caller;
  void* q = __real_malloc(size ? size : 1);
  g_outer_caller = nullptr;
  if (void* p = q) {
    set_owner(p, caller);
    note_big(size, caller, p);
    return p;
  }
  vita::log_heap_map("before a failed new");
  vita::console("[vita] new of %u KB failed, from free_main_memory%+d; largest free block %u KB",
                (unsigned)(size >> 10), (int)((intptr_t)caller - (intptr_t)&vita::free_main_memory),
                (unsigned)(vita::largest_free_block() >> 10));
  return real_new(size);
}
void* __wrap__Znwj(size_t size) {
  return new_or_log(size, __builtin_return_address(0), __real__Znwj);
}
void* __wrap__Znaj(size_t size) {
  return new_or_log(size, __builtin_return_address(0), __real__Znaj);
}
// Aligned allocations: C11's aligned_alloc, posix_memalign and C++17's new of over-aligned types
// (alignas(16) vectors) end in newlib's _memalign_r, which no wrapper above sees by its caller
void* __real_aligned_alloc(size_t align, size_t size);
int __real_posix_memalign(void** out, size_t align, size_t size);
void* __real__ZnwjSt11align_val_t(size_t size, std::align_val_t align);
void* __real__ZnajSt11align_val_t(size_t size, std::align_val_t align);
void* __wrap_aligned_alloc(size_t align, size_t size) {
  void* p = __real_aligned_alloc(align, size);
  set_owner(p, __builtin_return_address(0));
  note_big(size, __builtin_return_address(0), p);
  return p;
}
int __wrap_posix_memalign(void** out, size_t align, size_t size) {
  int r = __real_posix_memalign(out, align, size);
  if (r == 0) {
    set_owner(*out, __builtin_return_address(0));
    note_big(size, __builtin_return_address(0), *out);
  }
  return r;
}
void* __wrap__ZnwjSt11align_val_t(size_t size, std::align_val_t align) {
  void* p = __real__ZnwjSt11align_val_t(size, align);
  set_owner(p, __builtin_return_address(0));
  note_big(size, __builtin_return_address(0), p);
  return p;
}
void* __wrap__ZnajSt11align_val_t(size_t size, std::align_val_t align) {
  void* p = __real__ZnajSt11align_val_t(size, align);
  set_owner(p, __builtin_return_address(0));
  note_big(size, __builtin_return_address(0), p);
  return p;
}
}

namespace vita {

namespace {
SceUID g_goal_block = -1;
}

const char* data_dir() {
  return "ux0:data/opengoal";
}

u8* alloc_goal_memory(size_t size) {
  // USER_RW blocks come in 4 kB pages
  size_t rounded = (size + 0xfff) & ~(size_t)0xfff;
  g_goal_block =
      sceKernelAllocMemBlock("goal-memory", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, rounded, nullptr);
  if (g_goal_block < 0) {
    lg::error("[vita] couldn't allocate {} MB of GOAL memory: 0x{:08x} ({} MB free)", rounded >> 20,
              (u32)g_goal_block, free_main_memory() >> 20);
    return nullptr;
  }
  void* base = nullptr;
  sceKernelGetMemBlockBase(g_goal_block, &base);
  lg::info("[vita] GOAL memory: {} MB at {}, {} MB of main memory left", rounded >> 20, base,
           free_main_memory() >> 20);
  // GOAL code runs on stacks in GOAL memory, on this thread (the EE's), and calls the C kernel,
  // which makes system calls from there
  allow_stack_range(base, rounded);
  return (u8*)base;
}

void allow_stack_range(const void* base, size_t size) {
  // SceLibKernel keeps the running thread's stack bounds in two words of its TLS, below TPIDRURO
  // (found on a Vita Slim with vita/costack), and kills the app (stop reason 0x10006) when a
  // system call comes from a stack outside them. Vita3K doesn't check. Widened to take in the range
  // too, they stay a valid range for the thread's own stack.
  u32* tls;
  asm volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tls));
  const u32 low = (u32)(uintptr_t)base, high = low + (u32)size;
  u32& tls_low = tls[-509];
  u32& tls_high = tls[-510];
  const u32 was_low = tls_low, was_high = tls_high;
  tls_low = std::min(was_low, low);
  tls_high = std::max(was_high, high);
  lg::info("[vita] stack bounds of thread {:x}: {:08x} to {:08x}, now {:08x} to {:08x}",
           (u32)sceKernelGetThreadId(), was_low, was_high, (u32)tls_low, (u32)tls_high);
}

void free_goal_memory(u8*) {
  if (g_goal_block >= 0) {
    sceKernelFreeMemBlock(g_goal_block);
    g_goal_block = -1;
  }
}

namespace {
// before the other static initializers, so their exceptions get reported too
__attribute__((constructor(101))) void early_console() {
  init_console();
}
}  // namespace

namespace {
FILE* g_boot_log = nullptr;
}

void console(const char* fmt, ...) {
  char buf[1024];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  printf("%s\n", buf);
  if (g_boot_log) {
    fprintf(g_boot_log, "%s\n", buf);
    fflush(g_boot_log);
  }
}

void init_console() {
  static bool done = false;
  if (done) {
    return;
  }
  done = true;
  setvbuf(stdout, nullptr, _IONBF, 0);
  setvbuf(stderr, nullptr, _IONBF, 0);
  std::string dir = std::string(data_dir()) + "/log";
  sceIoMkdir(data_dir(), 0777);
  sceIoMkdir(dir.c_str(), 0777);
  sceIoMkdir((std::string(data_dir()) + "/cmd").c_str(), 0777);
  g_boot_log = fopen((dir + "/boot.log").c_str(), "w");
  std::set_terminate([] {
    if (auto e = std::current_exception()) {
      try {
        std::rethrow_exception(e);
      } catch (const std::exception& ex) {
        console("[vita] uncaught exception: %s", ex.what());
      } catch (...) {
        console("[vita] uncaught exception of an unknown type");
      }
    } else {
      console("[vita] std::terminate without an exception");
    }
    abort();
  });
  console("[vita] OpenGOAL runtime starting, %u MB of main memory free",
          (unsigned)(free_main_memory() >> 20));
}

void start_watchdog() {
  // a heartbeat in boot.log: shows whether the clocks advance and how full the heap is
  static std::thread t([] {
    auto start = std::chrono::steady_clock::now();
    for (int i = 0;; i++) {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count();
      struct mallinfo mi = mallinfo();
      console("[vita] heartbeat %d: steady %lld ms, process %llu ms, heap used %u MB of %u MB", i,
              (long long)ms, (unsigned long long)(sceKernelGetProcessTimeWide() / 1000),
              (unsigned)(mi.uordblks >> 20), (unsigned)(mi.arena >> 20));
      if (std::string level = level_heap_stats(); !level.empty()) {
        console("[vita]   %s", level.c_str());
      }
      console("[vita]   IOP threads (state/wait): %s", iop::vita_describe_iop().c_str());
      console("[vita]   EE: %s", vita_commands::status().c_str());
      console("[vita]   %s", vita_kernel::saved_stacks_status().c_str());
      const u32 grown = g_growth_count.load();
      g_growth_logged = std::max(g_growth_logged, grown > kGrowths ? grown - kGrowths : 0);
      for (; g_growth_logged < grown; g_growth_logged++) {
        const Growth& g = g_growth[g_growth_logged % kGrowths];
        console(
            "[vita] heap grew %u KB (arena now %u MB), last for %u KB from free_main_memory%+d, "
            "thread %x, renderer %s",
            g.grew >> 10, (unsigned)(mi.arena >> 20), g.size >> 10,
            (int)((intptr_t)g.caller - (intptr_t)&free_main_memory), (unsigned)g.thread,
            g.renderer[0] ? g.renderer : "-");
      }
      if (g_heap_map_every && i % g_heap_map_every == 0) {
        log_heap_map("heartbeat");
      }
      for (u32 n = std::min(g_big_count.load(), kBigAllocs); g_big_logged < n; g_big_logged++) {
        const BigAlloc& b = g_big[g_big_logged];
        console("[vita] allocation %u KB at %p from free_main_memory%+d", b.size >> 10, b.ptr,
                (int)((intptr_t)b.caller - (intptr_t)&free_main_memory));
      }
    }
  });
  t.detach();
}

namespace {
std::string read_file(const std::string& path, bool* found) {
  std::string text;
  FILE* f = fopen(path.c_str(), "rb");
  *found = f != nullptr;
  if (f) {
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
      text.append(buf, n);
    }
    fclose(f);
  }
  return text;
}
}  // namespace

std::vector<char*> runtime_args(int argc, char** argv) {
  bool have_env, have_emulator_env;
  // emulator-env.txt: settings for Vita3K that vita-data.py writes into its memory card only (a
  // Vita's bundle has none), then env.txt, a run's own, which can override them
  std::string env = read_file(std::string(data_dir()) + "/emulator-env.txt", &have_emulator_env) +
                    "\n" + read_file(std::string(data_dir()) + "/env.txt", &have_env);
  for (size_t pos = 0; pos < env.size();) {
    size_t end = env.find('\n', pos);
    std::string line = env.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    pos = end == std::string::npos ? env.size() : end + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
      line.pop_back();
    }
    size_t eq = line.find('=');
    if (!line.empty() && line[0] != '#' && eq != std::string::npos && eq > 0) {
      setenv(line.substr(0, eq).c_str(), line.substr(eq + 1).c_str(), 1);
      console("[vita] env %s", line.c_str());
    }
  }
  if (const char* big = getenv("OG_VITA_BIG_ALLOCS")) {
    g_big_threshold = (u32)atoi(big) << 10;
  }
  if (const char* every = getenv("OG_VITA_HEAP_MAP")) {
    start_heap_map((u32)std::max(1, atoi(every)));
  }
  {
    struct mallinfo mi = mallinfo();
    console("[vita] newlib's heap at main: %u KB in use, arena %u KB",
            (unsigned)(mi.uordblks >> 10), (unsigned)(mi.arena >> 10));
  }
  static std::vector<std::string> args;
  args.clear();
  args.push_back(argc > 0 && argv[0] ? argv[0] : "gk");
  const std::string data = data_dir();
  // the runtime's arguments, then the game's (after "--")
  std::vector<std::string> defaults = {"--disable-ansi",
                                       "-g",
                                       OG_VITA_GAME,
                                       "--proj-path",
                                       data,
                                       "--config-path",
                                       data + "/config",
                                       "--memcard-path",
                                       data + "/memcards/Mcd001.ps2",
                                       "--",
                                       "-boot",
                                       "-fakeiso"};
#ifdef OG_VITA_NO_RENDERER
  // without the renderer, the game runs as with --no-display
  defaults.insert(defaults.begin(), "--no-display");
#endif
  std::vector<std::string> words;
  // args.txt for Jak 1, args-<game>.txt for the others (their bundles can share the folder)
  const std::string game = OG_VITA_GAME;
  std::string path = data + (game == "jak1" ? "/args.txt" : "/args-" + game + ".txt");
  bool have_file = false;
  if (FILE* f = fopen(path.c_str(), "rb")) {
    have_file = true;
    std::string text;
    char buf[512];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
      text.append(buf, n);
    }
    fclose(f);
    std::string cur;
    for (char c : text) {
      if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
        if (!cur.empty()) {
          words.push_back(cur);
          cur.clear();
        }
      } else {
        cur.push_back(c);
      }
    }
    if (!cur.empty()) {
      words.push_back(cur);
    }
  }
  if (!have_file) {
    args.insert(args.end(), defaults.begin(), defaults.end());
  } else if (!words.empty() && words[0] == "+") {
    // "+ <args>": these runtime arguments added to the default command line
    auto dashes = std::find(defaults.begin(), defaults.end(), std::string("--"));
    args.insert(args.end(), defaults.begin(), dashes);
    args.insert(args.end(), words.begin() + 1, words.end());
    args.insert(args.end(), dashes, defaults.end());
  } else {
    args.insert(args.end(), words.begin(), words.end());
  }
  std::vector<char*> out;
  for (auto& a : args) {
    out.push_back(a.data());
  }
  // argv[argc] is null, past the end
  out.push_back(nullptr);
  out.pop_back();
  return out;
}

size_t largest_free_block() {
  // (through a volatile pointer: the compiler may drop a malloc whose block is only freed)
  static void* (*volatile probe_malloc)(size_t) = __real_malloc;
  // newlib's heap's, also on a thread whose allocations go to the level heap (the renderer's, in
  // a level's set up, logs its memory line there)
  bool* bypass = level_thread_bypass();
  const bool was = bypass && *bypass;
  if (bypass) {
    *bypass = true;
  }
  size_t largest = 0;
  for (size_t step = 128 * 1024 * 1024; step >= 64 * 1024; step /= 2) {
    if (void* p = probe_malloc(largest + step)) {
      free(p);
      largest += step;
    }
  }
  if (bypass) {
    *bypass = was;
  }
  return largest;
}

size_t free_main_memory() {
  SceKernelFreeMemorySizeInfo info;
  info.size = sizeof(info);
  if (sceKernelGetFreeMemorySize(&info) < 0) {
    return 0;
  }
  return (size_t)info.size_user;
}

}  // namespace vita
