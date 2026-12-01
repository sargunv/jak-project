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
#include <reent.h>
#include <string>
#include <thread>

#include "common/log/log.h"

#include "game/vita/vita_commands.h"
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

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
// Jak 2 gives 64 MB of it to vitaGL's own main memory pool instead (vita_display.cpp): what
// doesn't fit in video memory then stays out of newlib's heap, where its long-lived blocks among the
// loader's short-lived ones left Jak 2's title with 100 MB free in pieces under 1 MB.
int _newlib_heap_size_user = (OG_VITA_GAME[3] == '2' ? 216 : 280) * 1024 * 1024;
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
// (the link wraps it), past the largest it has been. The allocation that made it grow is noted with its caller, and the heartbeat
// logs it: an arena that keeps growing while the bytes in use don't is fragmentation, which ended a
// long session in an abort (docs/vita/ROADMAP.md, Next). Allocations inside newlib (stdio) don't go
// through the wrapped malloc, so their growth is put on the next allocation that does.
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
  void* p = __real_malloc(size);
  note_big(size, __builtin_return_address(0), p);
  return p;
}
void* __wrap_memalign(size_t align, size_t size) {
  void* p = __real_memalign(align, size);
  note_big(size, __builtin_return_address(0), p);
  return p;
}
// A new that's about to throw std::bad_alloc is logged first: its size and its caller (as an offset
// from vita::free_main_memory, for arm-vita-eabi-addr2line) and the largest block newlib's heap
// has left. libstdc++'s new is malloc, so this tries malloc and lets the real new throw.
static void* new_or_log(size_t size, const void* caller, void* (*real_new)(size_t)) {
  if (void* p = __real_malloc(size ? size : 1)) {
    note_big(size, caller, p);
    return p;
  }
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
  return (u8*)base;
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
      console("[vita]   IOP threads (state/wait): %s", iop::vita_describe_iop().c_str());
      console("[vita]   EE: %s", vita_commands::status().c_str());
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
  std::string env =
      read_file(std::string(data_dir()) + "/emulator-env.txt", &have_emulator_env) + "\n" +
      read_file(std::string(data_dir()) + "/env.txt", &have_env);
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
  size_t largest = 0;
  for (size_t step = 128 * 1024 * 1024; step >= 64 * 1024; step /= 2) {
    if (void* p = probe_malloc(largest + step)) {
      free(p);
      largest += step;
    }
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
