// costack (OGVT00006): which system calls work from a libco coroutine's stack on a Vita.
//
// The runtime's IOP threads are libco coroutines on stacks from malloc (game/system/IOP_Kernel.h).
// On a Vita Slim the runtime died creating the audio thread from one (sceKernelCreateThread, stop
// reason 0x10006), which Vita3K allows. This app makes the same calls from the main thread's own
// stack, then from a coroutine on a malloc'd 512 KB stack, logging before and after each one to
// ux0:data/opengoal/costack.log. Steps named in ux0:data/opengoal/costack-skip.txt (one per line)
// are skipped, to get past one that kills the app. It exits by itself.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include "../common/log.h"
#include "libco.h"

using vita_log::log;

namespace {

std::string g_skip;
const char* g_where = "";
cothread_t g_main_co;

int thread_entry(SceSize, void*) {
  return 7;
}

bool skipped(const char* step) {
  std::string key = std::string(g_where) + ":" + step;
  return g_skip.find(key) != std::string::npos;
}

template <typename F>
void step(const char* name, F f) {
  if (skipped(name)) {
    log("%s %s: skipped", g_where, name);
    return;
  }
  log("%s %s: calling", g_where, name);
  int r = f();
  log("%s %s: returned 0x%08x", g_where, name, (unsigned)r);
}

void run_steps() {
  char probe;
  log("%s: sp near %p", g_where, (void*)&probe);
  step("delay", [] { return sceKernelDelayThread(1000); });
  step("io", [] {
    SceUID fd = sceIoOpen("app0:eboot.bin", SCE_O_RDONLY, 0);
    if (fd < 0) {
      return fd;
    }
    char buf[16];
    int r = sceIoRead(fd, buf, sizeof(buf));
    sceIoClose(fd);
    return r;
  });
  step("sema", [] {
    SceUID s = sceKernelCreateSema("costack", 0, 0, 1, nullptr);
    if (s >= 0) {
      sceKernelDeleteSema(s);
    }
    return s;
  });
  step("create-thread", [] {
    SceUID t = sceKernelCreateThread("costack-c", thread_entry, 70, 64 * 1024, 0,
                                     SCE_KERNEL_CPU_MASK_USER_2, nullptr);
    if (t >= 0) {
      sceKernelDeleteThread(t);
    }
    return t;
  });
  step("start-thread", [] {
    SceUID t = sceKernelCreateThread("costack-s", thread_entry, 70, 64 * 1024, 0,
                                     SCE_KERNEL_CPU_MASK_USER_2, nullptr);
    if (t < 0) {
      return t;
    }
    int arg = 0;
    int r = sceKernelStartThread(t, sizeof(arg), &arg);
    int status = -1;
    if (r >= 0) {
      sceKernelWaitThreadEnd(t, &status, nullptr);
    }
    sceKernelDeleteThread(t);
    return r < 0 ? r : status;
  });
  step("std-thread", [] {
    int v = 0;
    std::thread t([&v] { v = 7; });
    t.join();
    return v;
  });
}

// The calling thread's TLS (TPIDRURO): SceLibKernel keeps per-thread data around it.
uint32_t* tls() {
  uint32_t* p;
  asm volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(p));
  return p;
}

// TLS words that hold the main thread's stack bounds, found by find_stack_words()
constexpr int kMaxWords = 16;
int g_word_index[kMaxWords];
uint32_t g_word_kind[kMaxWords];  // 0: the stack's low end, 1: its high end
int g_words = 0;
uint32_t g_co_low, g_co_high;

void find_stack_words() {
  SceKernelThreadInfo info;
  std::memset(&info, 0, sizeof(info));
  info.size = sizeof(info);
  sceKernelGetThreadInfo(sceKernelGetThreadId(), &info);
  const uint32_t low = (uint32_t)(uintptr_t)info.stack;
  const uint32_t high = low + (uint32_t)info.stackSize;
  uint32_t* t = tls();
  log("tls %p, stack %08x to %08x (%u KB)", (void*)t, (unsigned)low, (unsigned)high,
      (unsigned)(info.stackSize >> 10));
  for (int i = -512; i < 128; i++) {
    const uint32_t v = t[i];
    const bool near_low = v >= low - 0x100 && v <= low + 0x100;
    const bool near_high = v >= high - 0x100 && v <= high + 0x100;
    if (near_low || near_high) {
      log("  tls[%d] (offset %d) = %08x: %s%+d", i, i * 4, (unsigned)v,
          near_low ? "low" : "high", (int)(v - (near_low ? low : high)));
      if (g_words < kMaxWords && (v == low || v == high)) {
        g_word_index[g_words] = i;
        g_word_kind[g_words] = v == high;
        g_words++;
      }
    }
  }
}

void coroutine() {
  // with costack-patch-tls in the skip file's place: point the stack words at this stack
  uint32_t saved[kMaxWords];
  const bool patch = g_skip.find("patch-tls") != std::string::npos;
  if (patch) {
    for (int i = 0; i < g_words; i++) {
      saved[i] = tls()[g_word_index[i]];
      tls()[g_word_index[i]] = g_word_kind[i] ? g_co_high : g_co_low;
    }
  }
  // with widen-tls: one range over both stacks, set once and left (the runtime's way)
  if (g_skip.find("widen-tls") != std::string::npos) {
    for (int i = 0; i < g_words; i++) {
      uint32_t& w = tls()[g_word_index[i]];
      w = g_word_kind[i] ? (w > g_co_high ? w : g_co_high) : (w < g_co_low ? w : g_co_low);
    }
    log("widened: %08x to %08x", (unsigned)tls()[-509], (unsigned)tls()[-510]);
  }
  g_where = patch ? "coroutine (TLS patched)" : "coroutine";
  run_steps();
  if (patch) {
    for (int i = 0; i < g_words; i++) {
      tls()[g_word_index[i]] = saved[i];
    }
  }
  co_switch(g_main_co);
  for (;;) {
  }
}

}  // namespace

int main() {
  vita_log::open("ux0:data/opengoal/costack.log");
  log("costack: system calls from a libco coroutine's stack");
  if (FILE* f = std::fopen("ux0:data/opengoal/costack-skip.txt", "r")) {
    char line[128];
    while (std::fgets(line, sizeof(line), f)) {
      g_skip += line;
    }
    std::fclose(f);
  }
  g_where = "main";
  run_steps();
  find_stack_words();
  g_main_co = co_active();
  cothread_t co = co_create(0x80000, coroutine);
  g_co_low = (uint32_t)(uintptr_t)co;
  g_co_high = g_co_low + 0x80000;
  log("coroutine stack: %p", (void*)co);
  co_switch(co);
  log("costack: done");
  sceKernelExitProcess(0);
  return 0;
}
