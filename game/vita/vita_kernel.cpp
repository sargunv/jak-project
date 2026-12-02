/*!
 * @file vita_kernel.cpp
 * The GOAL kernel on the PS Vita: linking native code into objects, calls between C++ and GOAL,
 * and the kernel's asm functions written natively (see vita_kernel.h).
 *
 * The thread model is GOAL's, as in jak-vita's design for its ARM kernel
 * (docs/notas/diseno_kernel_arm.md in https://github.com/Diegoio68/jak-vita, ISC) and this fork's
 * arm64 native suspend (game/goal2c/goal2c_jak1.cpp):
 * - The kernel (kernel-dispatcher) runs on the GOAL kernel stack at the top of GOAL memory, and
 *   every process's main thread on *dram-stack*, as on the PS2. GOAL code must run on stacks in
 *   GOAL memory: its stack variables are GOAL addresses.
 * - thread-resume saves the kernel's context (vk_save) and either starts the thread's function on
 *   its stack (a thread set up by set-to-run) or copies its saved stack back to the same address
 *   and jumps into its saved context.
 * - thread-suspend saves the thread's context, copies [sp, stack-top) to a buffer outside GOAL
 *   memory (C frames are bigger than GOAL's, and don't fit the thread's 256-byte save area) and
 *   jumps back to the kernel. The thread's save area holds {magic, id, cookie} to find the buffer
 *   again, also after the process is relocated.
 * - return-from-thread(-dead), reset-and-call, catch frames and throw are context saves and jumps.
 *   A catch frame keeps its context inside itself, in GOAL's rreg area, so it moves with the stack.
 */

#include "vita_kernel.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/goal_constants.h"
#include "common/link_types.h"
#include "common/log/log.h"
#include "common/symbols.h"

#include "game/goal2c/goal2c_jak1.h"
#include "game/kernel/common/klink.h"
#include "game/kernel/common/kscheme.h"
#include "game/kernel/jak1/kprint.h"
#include "game/kernel/jak1/kscheme.h"
#include "game/kernel/jak2/kprint.h"
#include "game/kernel/jak2/kscheme.h"
#include "game/kernel/jak3/kprint.h"
#include "game/kernel/jak3/kscheme.h"
#include "game/runtime.h"
#include "goalc/c_backend/runtime/goal2c_rt.h"

#include "fmt/format.h"

// ---- asm_funcs_armv7.S ----
struct vk_ctx {
  u32 r[8];  // r4-r11
  u32 sp, lr;
  u64 d[8];  // d8-d15
};
static_assert(sizeof(vk_ctx) == 104, "vk_ctx layout is fixed by asm_funcs_armv7.S");

extern "C" {
__attribute__((returns_twice)) int vk_save(vk_ctx* ctx);
[[noreturn]] void vk_jump(const vk_ctx* ctx, int value);
u64 vk_call_on_stack(void* sp, void* fn, u64 a0, u64 a1, u64 a2);
[[noreturn]] void vk_run_on_stack(void* sp, void* fn, void* then, const u64* args);
void* g2c_rt_bad_call(uint32_t fn);
void g2c_rt_wide_arg(bool lost, uint32_t fn);

// ---- goal2c's runtime (goal2c_rt.h), for the generated C ----
uint8_t* g2c_mem = nullptr;
uint64_t g2c_pp = 0;
uint64_t* g2c_pp_ptr = &g2c_pp;
// the range of the native functions installed (G2C_NATIVE_CHECK)
uintptr_t g2c_native_lo = UINTPTR_MAX, g2c_native_hi = 0;

// The generated C (vita/scripts/vita-goal2c.py writes registry.c). Without it, this empty list.
__attribute__((weak)) extern const g2c_file_info* const g2c_vita_files[] = {nullptr};
}

namespace vita_kernel {
namespace {

using Fn8 = u64 (*)(u64, u64, u64, u64, u64, u64, u64, u64);
using Fn3 = u64 (*)(u64, u64, u64);

std::unordered_map<std::string, const g2c_file_info*> g_files;
// the segments of each object linked, to name the place of a bad call
struct LinkedSeg {
  std::string obj;
  int seg;
  u32 start, end;
};
std::vector<LinkedSeg> g_linked;
// installed functions' names by address, for GOAL2C_CHECK_WIDE's log (g2c_rt_wide_arg)
std::unordered_map<u32, const char*> g_fn_names;
ObjectFileHeader* g_cur_ofh = nullptr;
const char* g_cur_obj = "";

// GOAL field access: a basic's fields are at their offset from the start of the object, which is
// 4 bytes before the basic's address (the type tag).
inline u32& f32(u32 basic, u32 offset) {
  return *(u32*)(g_ee_main_mem + basic + offset - 4);
}
inline u64& f64(u32 basic, u32 offset) {
  return *(u64*)(g_ee_main_mem + basic + offset - 4);
}
inline u8* host(u32 goal) {
  return g_ee_main_mem + goal;
}

// thread fields (gkernel-h.gc)
constexpr u32 kThreadProcess = 8, kThreadPc = 24, kThreadSp = 28, kThreadStackTop = 32,
              kThreadRreg = 40, kThreadStack = 128;
// process fields: Jak 1's (Jak 2's process-tree has a clock before them; set in reset())
u32 kProcStatus = 36, kProcPid = 40, kProcTopThread = 48, kProcStackFrameTop = 92;
bool g_jak2 = false;  // Jak 2 or Jak 3: symbols and process fields as Jak 2's
bool g_jak3 = false;
// *dram-stack*'s size (DPROCESS_STACK_SIZE) and the part processes run on (PROCESS_STACK_SIZE),
// and the fake scratchpad stack's top and the end of the work data below it (gkernel.gc)
u32 kDramStack = 0x8000, kProcessStack = 0x6000, kSpadTop = 0x8000, kSpadLo = 0x4000;
// stack-frame / catch-frame fields
constexpr u32 kFrameName = 4, kFrameNext = 8, kCatchCtx = 64;  // ctx in the rreg area

u32 sym(const char* name) {
  if (g_jak3) {
    return jak3::intern_from_c(-1, 0, name).offset;
  }
  return g_jak2 ? jak2::intern_from_c(name).offset : jak1::intern_from_c(name).offset;
}

//! A symbol's value: the symbol's word in Jak 1, the word before it from Jak 2 on.
u32& sym_value(u32 s) {
  return *(u32*)host(g_jak2 ? s - 1 : s);
}

// ---- the kernel's context, saved by thread-resume and reset-and-call ----
vk_ctx g_kernel_ctx;
u64 g_kernel_ret = 0;
u64 g_throw_value = 0;
u32 g_bootstrap_fn = 0;  // set-to-run-bootstrap's function object: a thread to start
u32 g_sym_running = 0, g_sym_suspended = 0;

// ---- saved stacks of suspended threads ----
constexpr u32 kSuspendMagic = 0x53433256;  // "V2CS"
struct SuspendBuf {
  u32 cookie = 0;  // 0 = free
  u32 pid = 0;
  vk_ctx ctx;
  u8* sp = nullptr;
  std::vector<u8> data;
};
std::vector<SuspendBuf> g_susp;
std::vector<u32> g_susp_free;
u32 g_susp_cookie = 0;
u64 g_susp_count = 0;
size_t g_susp_bytes_max = 0;
// for the heartbeat (another thread): slots, slots in use, copies collected (susp_collect)
std::atomic<u32> g_susp_slots{0}, g_susp_used{0};
std::atomic<u64> g_susp_collected{0};

u32 thread_pid(u32 thread) {
  u32 proc = f32(thread, kThreadProcess);
  return proc ? f32(proc, kProcPid) : 0;
}

int susp_lookup(u32 thread) {
  u32 magic = f32(thread, kThreadStack), id = f32(thread, kThreadStack + 4),
      cookie = f32(thread, kThreadStack + 8);
  if (magic != kSuspendMagic || id >= g_susp.size() || g_susp[id].cookie == 0 ||
      g_susp[id].cookie != cookie || g_susp[id].pid != thread_pid(thread)) {
    return -1;
  }
  return (int)id;
}

void susp_free(u32 id) {
  g_susp_used--;
  g_susp[id].cookie = 0;
  std::vector<u8>().swap(g_susp[id].data);
  g_susp_free.push_back(id);
}

// process-tree's brother and child, (pointer process-tree)s (Jak 2's: set in reset())
u32 kTreeBrother = 16, kTreeChild = 20;
// g_susp's size at which the next collection runs
size_t g_susp_collect_at = 256;

/*!
 * Frees the copies no thread can resume: a process killed while suspended (deactivated by another,
 * or with its level) never resumes, and its copy used to stay forever (10,629 of them after two
 * passes of a display soak). Only processes in *active-pool*'s tree run, so a copy is kept when a
 * thread found there names it as susp_lookup reads it (magic, slot, cookie and its process's pid),
 * wherever GOAL has moved the process since. Addresses are checked before they're read; a word that
 * only looks like a thread can keep a copy, never free one that's in use.
 */
void susp_collect() {
  auto in_mem = [](u32 addr) { return addr >= 0x1000 && addr + 256 < (u32)EE_MAIN_MEM_SIZE; };
  auto deref = [&](u32 p) { return in_mem(p) && p != (u32)s7.offset ? *(u32*)host(p) : 0u; };
  std::vector<u8> live(g_susp.size(), 0);
  std::vector<u32> todo = {sym_value(sym("*active-pool*"))};
  for (int visited = 0; !todo.empty() && visited < 200000; visited++) {
    const u32 node = todo.back();
    todo.pop_back();
    if (!in_mem(node) || node == (u32)s7.offset) {
      continue;
    }
    for (u32 thread : {f32(node, kProcTopThread - 4), f32(node, kProcTopThread)}) {
      if (in_mem(thread) && in_mem(thread + kThreadStack)) {
        const int id = susp_lookup(thread);
        if (id >= 0) {
          live[id] = 1;
        }
      }
    }
    for (u32 next : {deref(f32(node, kTreeChild)), deref(f32(node, kTreeBrother))}) {
      if (next) {
        todo.push_back(next);
      }
    }
  }
  size_t kept = 0;
  for (u32 id = 0; id < g_susp.size(); id++) {
    if (g_susp[id].cookie == 0) {
      continue;
    }
    if (live[id]) {
      kept++;
    } else {
      susp_free(id);
      g_susp_collected++;
    }
  }
  g_susp_collect_at = std::max<size_t>(256, 2 * kept);
  g_susp_used = kept;
}

u64 call_native8(u32 fn, const u64* a) {
  return ((Fn8)native_of(fn))(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
}

// ---- the kernel's asm functions ----

[[noreturn]] void to_kernel(u64 value) {
  g_kernel_ret = value;
  vk_jump(&g_kernel_ctx, 1);
}

//! return-from-thread: back to the kernel context, returning value (the thread's result).
[[noreturn]] void k_return_from_thread(u64 value) {
  to_kernel(value);
}

//! return-from-thread-dead: deactivate the process (pp), then back to the kernel.
[[noreturn]] void k_return_from_thread_dead(u64) {
  u32 proc = (u32)g2c_pp;
  u64 r = 0;
  if (proc) {
    u32 type = *(u32*)host(proc - 4);
    u64 a[8] = {proc, 0, 0, 0, 0, 0, 0, 0};
    r = call_native8(*(u32*)host(type + 16 + 4 * 10), a);  // deactivate (method 10)
  }
  to_kernel(r);
}

//! reset-and-call (thread, func): run func on the thread's stack, returning to the kernel.
u64 k_reset_and_call(u64 thread_, u64 func) {
  u32 thread = (u32)thread_;
  u32 proc = f32(thread, kThreadProcess);
  g2c_pp = proc;
  f32(proc, kProcStatus) = g_sym_running;
  f32(proc, kProcTopThread) = thread;
  if (vk_save(&g_kernel_ctx)) {
    return g_kernel_ret;
  }
  // GOAL jumps to func with the argument registers as they are: (thread, func)
  const u64 args[8] = {thread_, func, 0, 0, 0, 0, 0, 0};
  vk_run_on_stack(host(f32(thread, kThreadStackTop)), native_of((u32)func),
                  (void*)&k_return_from_thread, args);
}

//! thread-suspend (method 10 of cpu-thread), with the thread in pp.
u64 k_thread_suspend(u64) {
  u32 thread = (u32)g2c_pp;
  u32 proc = f32(thread, kThreadProcess);
  int found = susp_lookup(thread);
  u32 id;
  if (found >= 0) {
    id = (u32)found;  // the copy of this thread's last suspension: replaced
  } else if (!g_susp_free.empty() ||
             (g_susp.size() >= g_susp_collect_at && (susp_collect(), !g_susp_free.empty()))) {
    id = g_susp_free.back();
    g_susp_free.pop_back();
  } else {
    id = (u32)g_susp.size();
    g_susp.emplace_back();
    g_susp_slots = g_susp.size();
  }
  SuspendBuf* buf = &g_susp[id];
  if (vk_save(&buf->ctx) == 0) {
    u8* sp = (u8*)(uintptr_t)buf->ctx.sp;
    u8* top = host(f32(thread, kThreadStackTop));
    buf->sp = sp;
    buf->data.assign(sp, top);
    buf->pid = thread_pid(thread);
    if (buf->cookie == 0) {
      g_susp_used++;
    }
    buf->cookie = ++g_susp_cookie ? g_susp_cookie : ++g_susp_cookie;
    g_susp_count++;
    if (buf->data.size() > g_susp_bytes_max) {
      g_susp_bytes_max = buf->data.size();
    }
    f32(thread, kThreadStack) = kSuspendMagic;
    f32(thread, kThreadStack + 4) = id;
    f32(thread, kThreadStack + 8) = buf->cookie;
    f32(thread, kThreadSp) = (u32)(sp - g_ee_main_mem);
    f32(thread, kThreadPc) = 0;  // not set-to-run-bootstrap: resume restores the context
    f32(proc, kProcStatus) = g_sym_suspended;
    g2c_pp = 0;
    to_kernel(0);
  }
  // resumed: thread-resume copied the stack back and set pp to the process
  return 0;
}

//! GOAL2C_SCRUB_STACK in deterministic mode, as the desktop's native suspend
//! (g2c_resume_restore in game/goal2c/goal2c_jak1.cpp): zeroes the dead part of the two stacks
//! processes share, below sp, so code that reads uninitialized stack reads zeros there too, not
//! what other frames left (C frames on ARMv7 aren't the desktop's).
void scrub_stack(u32 top, u32 sp) {
  static const bool scrub =
      std::getenv("GOAL2C_SCRUB_STACK") != nullptr && goal2c_runtime::deterministic_mode();
  if (!scrub) {
    return;
  }
  u32 lo = top;
  u32 dram = sym_value(sym("*dram-stack*"));  // *kernel-dram-stack* is its top
  u32 spad = sym_value(sym("*fake-scratchpad-stack*"));
  if (dram >= 0x1000 && dram != (u32)s7.offset && top == dram + kDramStack) {
    lo = top - kProcessStack + 0x200;
  } else if (spad && top == spad + kSpadTop) {
    lo = spad + kSpadLo;
  }
  if (lo < sp && sp <= top) {
    memset(host(lo), 0, sp - lo);
  }
}

//! thread-resume (method 11 of cpu-thread), from the kernel.
u64 k_thread_resume(u64 thread_) {
  u32 thread = (u32)thread_;
  u32 proc = f32(thread, kThreadProcess);
  if (vk_save(&g_kernel_ctx)) {
    return g_kernel_ret;
  }
  f32(proc, kProcTopThread) = thread;
  f32(proc, kProcStatus) = g_sym_running;
  g2c_pp = proc;
  if (f32(thread, kThreadPc) == g_bootstrap_fn) {
    // set-to-run-bootstrap: call rreg0 with rreg1..6, and deactivate when it returns
    u64 args[8] = {f64(thread, kThreadRreg + 8),
                   f64(thread, kThreadRreg + 16),
                   f64(thread, kThreadRreg + 24),
                   f64(thread, kThreadRreg + 32),
                   f64(thread, kThreadRreg + 40),
                   f64(thread, kThreadRreg + 48),
                   0,
                   0};
    u32 func = (u32)f64(thread, kThreadRreg);
    // a thread's first run scrubs too, from its stack's top, as the desktop's start does
    // (g2c_resume_restore with sp at the top): its frames go where other code's frames were
    scrub_stack(f32(thread, kThreadStackTop), f32(thread, kThreadStackTop));
    vk_run_on_stack(host(f32(thread, kThreadStackTop)), native_of(func),
                    (void*)&k_return_from_thread_dead, args);
  }
  int id = susp_lookup(thread);
  if (id < 0) {
    lg::error("[vita] thread-resume: thread #x{:x} of process #x{:x} has no saved stack", thread,
              proc);
    to_kernel(0);
  }
  SuspendBuf* buf = &g_susp[id];
  scrub_stack(f32(thread, kThreadStackTop), (u32)(buf->sp - g_ee_main_mem));
  // the kernel runs on its own stack, so the thread's stack can be written back now
  memcpy(buf->sp, buf->data.data(), buf->data.size());
  // the slot is free for the next suspension (its context stays put until it's reused, and
  // nothing suspends before the jump)
  susp_free((u32)id);
  vk_jump(&buf->ctx, 1);
}

//! (method 0 catch-frame): run func with the 6 parameters in a catch frame.
u64 k_catch_frame_new(u64 allocation, u64 type, u64 name, u64 func, u64 param_block) {
  u32 frame = (u32)allocation + 4;
  f32(frame, 0) = (u32)type;
  f32(frame, kFrameName) = (u32)name;
  u32 pp = (u32)g2c_pp;
  f32(frame, kFrameNext) = f32(pp, kProcStackFrameTop);
  f32(pp, kProcStackFrameTop) = frame;
  vk_ctx* ctx = (vk_ctx*)host(frame + kCatchCtx - 4);
  if (vk_save(ctx)) {
    // thrown to: throw-dispatch already unlinked the frame
    return g_throw_value;
  }
  const u64* p = (const u64*)host((u32)param_block);
  u64 a[8] = {p[0], p[1], p[2], p[3], p[4], p[5], 0, 0};
  u64 ret = call_native8((u32)func, a);
  u32 cur = (u32)g2c_pp;
  f32(cur, kProcStackFrameTop) = f32(f32(cur, kProcStackFrameTop), kFrameNext);
  return ret;
}

//! throw-dispatch (catch-frame, value)
[[noreturn]] u64 k_throw_dispatch(u64 frame_, u64 value) {
  u32 frame = (u32)frame_;
  f32((u32)g2c_pp, kProcStackFrameTop) = f32(frame, kFrameNext);
  g_throw_value = value;
  vk_jump((vk_ctx*)host(frame + kCatchCtx - 4), 1);
}

u64 k_set_to_run_bootstrap() {
  lg::error("[vita] set-to-run-bootstrap called directly");
  return 0;
}

u64 k_untranslated() {
  lg::error("[vita] called a GOAL function that has no native code (returning 0)");
  return 0;
}

u64 k_nothing() {
  return 0;
}

struct KernelNative {
  const char* name;
  void* fn;
};
const KernelNative kKernelNatives[] = {
    {"return-from-thread", (void*)&k_return_from_thread},
    {"return-from-thread-dead", (void*)&k_return_from_thread_dead},
    {"reset-and-call", (void*)&k_reset_and_call},
    {"(method 10 cpu-thread)", (void*)&k_thread_suspend},
    {"(method 11 cpu-thread)", (void*)&k_thread_resume},
    {"(method 0 catch-frame)", (void*)&k_catch_frame_new},
    {"throw-dispatch", (void*)&k_throw_dispatch},
    {"set-to-run-bootstrap", (void*)&k_set_to_run_bootstrap},
};

void* kernel_native(const char* name) {
  for (auto& k : kKernelNatives) {
    if (!strcmp(k.name, name)) {
      return k.fn;
    }
  }
  return nullptr;
}

bool on_goal_stack() {
  u8* sp = (u8*)__builtin_frame_address(0);
  return sp >= g_ee_main_mem && sp < g_ee_main_mem + EE_MAIN_MEM_SIZE;
}

u8* goal_kernel_stack() {
  return g_ee_main_mem + EE_MAIN_MEM_SIZE - GOAL_STACK_TOP_OFFSET;
}

// GOAL code runs on GOAL stacks, in GOAL memory, and there's one kernel stack: only the game's
// thread may start GOAL code on it. Another thread doing so (the renderer once called Jak 2's VIF
// interrupt handler) writes its frames over the frames the game's thread has there.
std::atomic<std::thread::id> g_goal_thread{};

bool may_use_kernel_stack(u32 fn) {
  auto me = std::this_thread::get_id();
  std::thread::id none{};
  if (g_goal_thread.compare_exchange_strong(none, me) || none == me) {
    return true;
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true)) {
    lg::error("[vita] GOAL function #x{:x} called from another thread than the game's: not run",
              fn);
  }
  return false;
}

}  // namespace

void set_native(u32 fn, void* native) {
  uintptr_t p = (uintptr_t)native;
  if (p < g2c_native_lo) {
    g2c_native_lo = p;
  }
  if (p > g2c_native_hi) {
    g2c_native_hi = p;
  }
  *(u32*)host(fn) = (u32)p;
}

void* native_of(u32 fn) {
  void* p = (void*)(uintptr_t)(*(u32*)host(fn));
  if ((uintptr_t)p - g2c_native_lo > g2c_native_hi - g2c_native_lo) {
    return g2c_rt_bad_call(fn);
  }
  return p;
}

void* native_nothing() {
  return (void*)&k_nothing;
}

void* native_zero() {
  return (void*)&k_nothing;
}

void* native_for_c_function(void* goal_c_fn, bool arg3_is_pp, bool stack_args, const char* what) {
  auto* d = (const NativeCFunction*)goal_c_fn;
  if (!d || d->magic != kNativeCMagic) {
    lg::error("[vita] {}: a C function without GOAL_C_FN adapters, it will return 0", what);
    return (void*)&k_untranslated;
  }
  if (stack_args) {
    return d->call_stack ? (void*)d->call_stack : (void*)&k_untranslated;
  }
  return arg3_is_pp ? (void*)d->call_pp : (void*)d->call;
}

std::string saved_stacks_status() {
  return fmt::format("saved stacks: {} in use of {} slots, {} collected", g_susp_used.load(),
                     g_susp_slots.load(), g_susp_collected.load());
}

void reset() {
  g_jak3 = g_game_version == GameVersion::Jak3;
  g_jak2 = g_game_version == GameVersion::Jak2 || g_jak3;
  if (g_jak3) {
    kDramStack = 0x10000, kProcessStack = 0x8000, kSpadTop = 0x20000, kSpadLo = 0x18200;
  } else {
    kDramStack = 0x8000, kProcessStack = 0x6000, kSpadTop = 0x8000, kSpadLo = 0x4000;
  }
  if (g_jak2) {
    kProcStatus = 40, kProcPid = 44, kProcTopThread = 52, kProcStackFrameTop = 108;
    kTreeBrother = 20, kTreeChild = 24;
  } else {
    kProcStatus = 36, kProcPid = 40, kProcTopThread = 48, kProcStackFrameTop = 92;
    kTreeBrother = 16, kTreeChild = 20;
  }
  g2c_mem = g_ee_main_mem;
  g2c_pp = 0;
  g_files.clear();
  int n = 0;
  for (auto f = g2c_vita_files; *f; f++, n++) {
    g_files[(*f)->obj_name] = *f;
  }
  g_susp.clear();
  g_susp_free.clear();
  g_susp_count = 0;
  g_susp_bytes_max = 0;
  g_susp_collect_at = 256;
  g_susp_collected = 0;
  g_susp_slots = 0;
  g_susp_used = 0;
  g_bootstrap_fn = 0;
  g_sym_running = g_sym_suspended = 0;
  lg::info("[vita] native code for {} objects", n);
}

void link_object(const char* name_in, ObjectFileHeader* ofh, u32 entry) {
  std::string name = name_in;
  auto slash = name.find_last_of("/\\");
  if (slash != std::string::npos) {
    name = name.substr(slash + 1);
  }
  if (name == "gcommon") {
    reset();
    g_linked.clear();
  }
  auto it = g_files.find(name);
  if (it == g_files.end()) {
    lg::error("[vita] {}: no native code for this object; its functions can't run", name);
    return;
  }
  const g2c_file_info* info = it->second;
  for (int seg = 0; seg < N_SEG; seg++) {
    if (ofh->code_infos[seg].size) {
      g_linked.push_back({name, seg, ofh->code_infos[seg].offset,
                          ofh->code_infos[seg].offset + ofh->code_infos[seg].size});
    }
  }
  for (int seg = 0; seg < N_SEG; seg++) {
    if (seg == DEBUG_SEGMENT && ofh->code_infos[seg].size == 0) {
      continue;  // the debug segment is only loaded with -debug
    }
    if (ofh->code_infos[seg].size != info->seg_sizes[seg]) {
      lg::error(
          "[vita] {}: the object differs from the one translated to C (segment {}: {} vs {} "
          "bytes); rebuild the data bundle and the runtime from the same build",
          name, seg, ofh->code_infos[seg].size, info->seg_sizes[seg]);
      return;
    }
  }
  g_cur_ofh = ofh;
  g_cur_obj = info->obj_name;
  info->link();
  g_cur_ofh = nullptr;

  int installed = 0, kernel = 0, missing = 0, typed = 0;
  for (auto* e = info->funcs; e->name; e++) {
    if (e->flags & G2C_FN_TOP_LEVEL) {
      if (e->fn) {
        set_native(entry, e->fn);
      } else {
        lg::error("[vita] {}: its top level has no native code", name);
        set_native(entry, (void*)&k_untranslated);
      }
      continue;
    }
    if (e->seg < 0 || e->seg >= N_SEG || e->offset < 0 || ofh->code_infos[e->seg].size == 0) {
      if (e->seg != DEBUG_SEGMENT) {
        lg::debug("[vita] {}: {} has no known place", name, e->name);
      }
      continue;
    }
    u32 at = ofh->code_infos[e->seg].offset + (u32)e->offset;
    void* fn = e->fn;
    if (!fn) {
      fn = kernel_native(e->name);
      if (fn) {
        kernel++;
      } else {
        lg::warn("[vita] {}: {} has no native code; calls to it return 0", name, e->name);
        fn = (void*)&k_untranslated;
        missing++;
      }
    }
    if (!strcmp(e->name, "set-to-run-bootstrap")) {
      g_bootstrap_fn = at;
    }
    set_native(at, fn);
    g_fn_names[at] = e->name;
    if (e->length >= 12) {
      // the typed calling convention (goalc/c_backend/LLVMBackend.h): the typed entry and its
      // signature's code, or nothing, so typed callers use the 64-bit entry.
      // OG_VITA_NO_TYPED=1 leaves them out: every typed call then goes through its adapter.
      static const bool no_typed = [] {
        const char* e = getenv("OG_VITA_NO_TYPED");
        return e && *e == '1';
      }();
      bool typed_entry = e->fn_typed && !no_typed;
      u32* words = (u32*)host(at);
      words[1] = typed_entry ? (u32)(uintptr_t)e->fn_typed : 0;
      words[2] = typed_entry ? e->typed_sig : 0;
      typed += typed_entry ? 1 : 0;
    }
    installed++;
  }
  if (name == "gkernel") {
    g_sym_running = sym("running");
    g_sym_suspended = sym("suspended");
  }
  lg::debug("[vita] {}: {} functions native ({} kernel, {} missing, {} typed)", name, installed,
            kernel, missing, typed);
}

u64 call_goal(u32 fn, u64 a, u64 b, u64 c, u64 pp) {
  bool nested = on_goal_stack();
  if (!nested && !may_use_kernel_stack(fn)) {
    return 0;
  }
  u64 old_pp = g2c_pp;
  g2c_pp = pp;
  u64 r;
  if (nested) {
    r = ((Fn3)native_of(fn))(a, b, c);
  } else {
    r = vk_call_on_stack(goal_kernel_stack(), native_of(fn), a, b, c);
  }
  g2c_pp = old_pp;
  return r;
}

u64 call_goal_on_stack(u32 fn, u8* stack_top, u64 pp) {
  u64 old_pp = g2c_pp;
  g2c_pp = pp;
  u64 r = vk_call_on_stack(stack_top, native_of(fn), 0, 0, 0);
  g2c_pp = old_pp;
  return r;
}

namespace {
struct Call8 {
  u32 fn;
  const u64* args;
};
u64 call8_trampoline(u64 req, u64, u64) {
  auto* c = (const Call8*)(uintptr_t)req;
  return call_native8(c->fn, c->args);
}
}  // namespace

u64 call_goal8_on_goal_stack(u32 fn, const u64* args, u64 pp) {
  if (on_goal_stack()) {
    return call_goal8(fn, args, pp);
  }
  if (!may_use_kernel_stack(fn)) {
    return 0;
  }
  u64 old_pp = g2c_pp;
  g2c_pp = pp;
  Call8 c{fn, args};
  u64 r = vk_call_on_stack(goal_kernel_stack(), (void*)&call8_trampoline, (u64)(uintptr_t)&c, 0, 0);
  g2c_pp = old_pp;
  return r;
}

u64 call_goal8(u32 fn, const u64* args, u64 pp) {
  u64 old_pp = g2c_pp;
  g2c_pp = pp;
  u64 r = call_native8(fn, args);
  g2c_pp = old_pp;
  return r;
}

// ---- mips2c: a pool of thunks, one per registered function ----
namespace {
struct Mips2CSlot {
  Mips2CExec exec = nullptr;
  u32 stack_size = 0;
};
constexpr int kMips2CSlots = 512;
Mips2CSlot g_mips2c[kMips2CSlots];
int g_mips2c_used = 0;

template <int N>
u64 mips2c_thunk(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6, u64 a7) {
  const u64 a[8] = {a0, a1, a2, a3, a4, a5, a6, a7};
  return run_mips2c(g_mips2c[N].exec, g_mips2c[N].stack_size, a);
}

template <int... N>
constexpr std::array<void*, sizeof...(N)> make_thunks(std::integer_sequence<int, N...>) {
  return {(void*)&mips2c_thunk<N>...};
}
const auto kMips2CThunks = make_thunks(std::make_integer_sequence<int, kMips2CSlots>{});
}  // namespace

void* mips2c_native(Mips2CExec exec, u32 stack_size) {
  for (int i = 0; i < g_mips2c_used; i++) {
    if (g_mips2c[i].exec == exec) {
      return kMips2CThunks[i];
    }
  }
  if (g_mips2c_used >= kMips2CSlots) {
    lg::die("[vita] out of mips2c slots ({})", kMips2CSlots);
    return nullptr;
  }
  g_mips2c[g_mips2c_used] = {exec, stack_size};
  return kMips2CThunks[g_mips2c_used++];
}

}  // namespace vita_kernel

using namespace vita_kernel;

extern "C" {
namespace {
//! A symbol's address, or 0 if it doesn't exist.
u32 find_symbol(const char* name) {
  if (g_game_version == GameVersion::Jak3) {
    u32 s = jak3::find_symbol_from_c(0xffff, name).offset;
    return s > 1 ? s : 0;
  }
  if (g_game_version == GameVersion::Jak2) {
    u32 s = jak2::find_symbol_from_c(name).offset;
    return s > 1 ? s : 0;
  }
  return jak1::find_symbol_from_c(name).offset;
}
}  // namespace

uint32_t g2c_rt_symbol(const char* name) {
  u32 s = find_symbol(name);
  return s ? s : sym(name);
}

uint32_t g2c_rt_symbol_debug(const char* name) {
  if (u32 s = find_symbol(name)) {
    return s;
  }
  if (g_cur_ofh && g_cur_ofh->code_infos[DEBUG_SEGMENT].size) {
    return sym(name);  // the debug segment is loaded: as goalc's linker
  }
  return 0;  // only the debug segment's functions use it, and they aren't loaded
}

uint32_t g2c_rt_static(const char* obj_name, int seg, int offset) {
  if (!g_cur_ofh || strcmp(obj_name, g_cur_obj) || seg < 0 || seg >= N_SEG) {
    lg::error("[vita] static asked for outside its object's link: {} seg {} +{}", obj_name, seg,
              offset);
    return 0;
  }
  return g_cur_ofh->code_infos[seg].offset + (u32)offset;
}

void* g2c_rt_bad_call(uint32_t fn) {
  std::string where = "outside any linked object";
  for (auto it = g_linked.rbegin(); it != g_linked.rend(); ++it) {
    if (fn >= it->start && fn < it->end) {
      where = fmt::format("{} segment {} +#x{:x}", it->obj, it->seg, fn - it->start);
      break;
    }
  }
  static int logged = 0;
  if (logged < 50) {
    logged++;
    lg::error(
        "[vita] call to #x{:x} ({}) without native code (word #x{:08x}), from {}; returning 0", fn,
        where, *(u32*)host(fn), __builtin_return_address(0));
  }
  // A call to 0 is a call through a symbol (or a method) that has no value yet. With
  // OG_VITA_BAD_CALL_WATCH=<name>,<name>... (env.txt), the first one logs those symbols' values,
  // and for those that hold a type, its methods that are 0: list what the calling function uses.
  static bool watched = false;
  const char* watch = std::getenv("OG_VITA_BAD_CALL_WATCH");
  if (fn == 0 && !watched && watch) {
    watched = true;
    std::string out, list = watch;
    for (size_t pos = 0; pos <= list.size();) {
      size_t comma = list.find(',', pos);
      std::string name =
          list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      pos = comma == std::string::npos ? list.size() + 1 : comma + 1;
      u32 s = find_symbol(name.c_str());
      if (!s) {
        out += fmt::format(" {}=(no symbol)", name);
        continue;
      }
      u32 v = sym_value(s);
      out += fmt::format(" {}=#x{:x}", name, v);
      if (v >= 0x1000 && v < (u32)EE_MAIN_MEM_SIZE && (v & 7) == 4 &&
          *(u32*)host(v - 4) == sym_value(s7.offset + (g_jak2 ? jak2_symbols::FIX_SYM_TYPE_TYPE
                                                              : jak1_symbols::FIX_SYM_TYPE_TYPE))) {
        u32 count = *(u16*)host(v + 14);
        for (u32 m = 0; m < count && m < 512; m++) {
          if (*(u32*)host(v + 16 + 4 * m) == 0) {
            out += fmt::format(" (method {} is 0)", m);
          }
        }
      }
    }
    lg::error("[vita] at the first call to 0:{}", out);
  }
  return (void*)&k_untranslated;
}

/*!
 * GOAL2C_CHECK_WIDE=1 (goalc): a typed call passed a pointer-like argument with a nonzero upper
 * half to a callee whose typed entry isn't the expected one, so its adapter dropped that half.
 * Harmless unless the callee keeps that parameter in 64 bits (goalc/c_backend/LLVMBackend.cpp,
 * finish). Logs the callee, the caller's return address and a count, the first 50 times.
 */
void g2c_rt_wide_arg(bool lost, uint32_t fn) {
  static int logged = 0;
  static u64 count = 0;
  if (!lost) {
    return;
  }
  count++;
  if (logged < 50) {
    logged++;
    std::string where = "outside any linked object";
    for (auto it = g_linked.rbegin(); it != g_linked.rend(); ++it) {
      if (fn >= it->start && fn < it->end) {
        where = fmt::format("{} segment {} +#x{:x}", it->obj, it->seg, fn - it->start);
        break;
      }
    }
    auto n = g_fn_names.find(fn);
    lg::warn(
        "[vita] wide argument #{}: a typed call to {} (#x{:x}, {}) from {} dropped an upper "
        "half",
        count, n != g_fn_names.end() ? n->second : "?", fn, where, __builtin_return_address(0));
  }
}

void g2c_rt_break(void) {
  lg::warn("[vita] GOAL break (pp #x{:x})", (u32)g2c_pp);
}

void g2c_rt_jr(uint32_t fn,
               g2c_gpr sp,
               g2c_gpr ra,
               g2c_gpr a0,
               g2c_gpr a1,
               g2c_gpr a2,
               g2c_gpr a3) {
  if (sp) {
    // enter-state: the new state's code at the top of the main thread's stack, returning into
    // ra (return-from-thread-dead)
    const u64 args[8] = {a0, a1, a2, a3, 0, 0, 0, 0};
    void* then = ra ? native_of((u32)ra) : (void*)&k_return_from_thread;
    vk_run_on_stack((void*)(uintptr_t)sp, native_of(fn), then, args);
  }
  // deactivate and abandon-thread: a jump to return-from-thread
  u64 r = ((u64(*)(u64, u64, u64, u64))native_of(fn))(a0, a1, a2, a3);
  k_return_from_thread(r);
}
}

// The kernel's _format, minus the "suspend called without enough stack" check of the suspend
// macro (gkernel-h.gc, KERNEL_DEBUG): GOAL's save area is 256 bytes, C frames are bigger, and the
// native suspend saves the stack elsewhere anyway.
namespace {
bool suspend_stack_message(u64* args) {
  constexpr char kSuspendStackMsg[] = "ERROR: suspend called without enough stack";
  u32 fmt = (u32)args[1];
  return fmt &&
         !strncmp((const char*)host(fmt + 4), kSuspendStackMsg, sizeof(kSuspendStackMsg) - 1);
}
}  // namespace

u64 vita_format_jak1(u64* args) {
  return suspend_stack_message(args) ? 0 : (u64)(u32)format_impl_jak1(args);
}

u64 vita_format_jak2(u64* args) {
  return suspend_stack_message(args) ? 0 : (u64)(u32)format_impl_jak2(args);
}

u64 vita_format_jak3(u64* args) {
  return suspend_stack_message(args) ? 0 : (u64)(u32)format_impl_jak3(args);
}

// Jak 2 and Jak 3's kernels (kscheme.cpp) still write x86-64 trampolines for their C functions:
// they don't run on the Vita yet. These keep them linking.
extern "C" {
void _arg_call_systemv() {
  lg::die("[vita] Jak 2 and Jak 3 don't run on the Vita yet");
}
void _stack_call_systemv() {
  lg::die("[vita] Jak 2 and Jak 3 don't run on the Vita yet");
}
}
