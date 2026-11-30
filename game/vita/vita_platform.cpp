/*!
 * @file vita_platform.cpp
 * The PS Vita's side of the runtime: memory budgets, GOAL memory and paths.
 */

#include "vita_platform.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <malloc.h>
#include <string>
#include <thread>

#include "common/log/log.h"

#include "game/vita/vita_commands.h"
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

// newlib's heap (malloc, new) is a fixed block taken at startup. The app runs in extended memory
// mode (ATTRIBUTE2 = 12 in param.sfo, 365 MB in Vita3K): GOAL memory is its own block, and the
// rest of the C++ runtime (IOP memory, sound banks, file buffers) comes from this heap.
extern "C" {
#ifdef OG_VITA_NO_RENDERER
int _newlib_heap_size_user = 160 * 1024 * 1024;
#else
// and the renderer: its CPU side, the levels, and what doesn't fit in vitaGL's pools
// (game/vita/vita_display.cpp). GOAL memory is 64 MB on the Vita (common/goal_constants.h).
int _newlib_heap_size_user = 256 * 1024 * 1024;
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
    }
  });
  t.detach();
}

std::vector<char*> runtime_args(int argc, char** argv) {
  // env.txt: NAME=VALUE lines, the environment a desktop run would have (a Vita app gets none),
  // such as OG_FRAME_CAPTURE_FRAMES and OG_SCREENSHOT_DIR for frame captures
  if (FILE* f = fopen((std::string(data_dir()) + "/env.txt").c_str(), "rb")) {
    char line[512];
    while (fgets(line, sizeof(line), f)) {
      std::string l(line);
      while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) {
        l.pop_back();
      }
      auto eq = l.find('=');
      if (eq != std::string::npos && eq > 0) {
        setenv(l.substr(0, eq).c_str(), l.substr(eq + 1).c_str(), 1);
        console("[vita] env.txt: %s", l.c_str());
      }
    }
    fclose(f);
  }
  static std::vector<std::string> args;
  args.clear();
  args.push_back(argc > 0 && argv[0] ? argv[0] : "gk");
  std::string path = std::string(data_dir()) + "/args.txt";
  if (FILE* f = fopen(path.c_str(), "rb")) {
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
          args.push_back(cur);
          cur.clear();
        }
      } else {
        cur.push_back(c);
      }
    }
    if (!cur.empty()) {
      args.push_back(cur);
    }
  } else {
    std::string data = data_dir();
#ifdef OG_VITA_NO_RENDERER
    args.push_back("--no-display");
#endif
    for (const std::string& a :
         {std::string("--disable-ansi"), std::string("-g"), std::string("jak1"),
          std::string("--proj-path"), data, std::string("--config-path"), data + "/user",
          std::string("--"), std::string("-boot"), std::string("-fakeiso")}) {
      args.push_back(a);
    }
  }
  std::vector<char*> out;
  for (auto& a : args) {
    out.push_back(a.data());
  }
  out.push_back(nullptr);
  out.pop_back();
  return out;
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
