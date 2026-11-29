/*!
 * @file goal2c_jak1.cpp
 * goal2c mixed mode for Jak 1, and the deterministic runs that check it. See goal2c_jak1.h.
 * From jak-vita (https://github.com/Diegoio68/jak-vita, ISC), by Diego and contributors. jak-vita
 * runs mixed mode on x86-64 Linux; this fork's trampolines are for arm64, the desktop this fork
 * builds natively on Apple Silicon.
 *
 * How mixed mode works on arm64:
 * - GOAL -> C: each translated function gets a GOAL function object whose code loads the C
 *   function into x8 and &g_pp into x10 and jumps to g2c_arg_call (or g2c_q_call, for 128-bit
 *   arguments or return). The trampoline saves x20 (pp, the current process) to g_pp, calls the C
 *   function and reloads x20 from g_pp on return: if the C code switched processes, the GOAL
 *   caller sees the new pp. AAPCS64 already preserves what GOAL needs (x19-x28, low halves of
 *   v8-v15) and GOAL passes up to 8 arguments in x0-x7, like C.
 * - C -> GOAL: g2c_call_goal8 sets x20 (pp), x21 (symbol table), x22 (memory base) and x27
 *   (executable view base) and calls the function object through a pad in GOAL memory, so the
 *   GOAL code sees a return address in GOAL memory (catch frames keep it as a 32-bit GOAL
 *   address). It saves q8-q15 whole, since GOAL only preserves their low 32 bits.
 * - 128-bit arguments (v1-v8) and return (v0): g2c_q_call stores x0-x7 and q1-q8 in arrays for
 *   the function's __q wrapper; g2c_call_goal_q loads them back.
 * - Statics: the C asks for (segment, offset); the segment base comes from the header of the
 *   object being linked. The same for the addresses of lambdas (mov-fa).
 * - Functions without a symbol or method (lambdas: states, anonymous behaviors): their goalc code
 *   is patched in place with a jump to the C entry (if it's at least 20 bytes long).
 * - Functions that write pp (suspend, with-proc) stay in goalc code: jak-vita's native suspend,
 *   which makes room for C frames on a suspended stack, isn't ported to arm64 yet.
 * - C entry objects live outside GOAL's heaps, in the unused gap between the end of the global
 *   heap and the debug heap, so the heap matches an all-goalc run byte for byte and the DMA
 *   chains of both runs can be compared.
 */
#include "goal2c_jak1.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "common/dma/dma_chain_read.h"
#include "common/log/log.h"
#include "common/symbols.h"

#include "game/kernel/common/codegen.h"
#include "game/kernel/common/kernel_types.h"
#include "game/kernel/common/klink.h"
#include "game/kernel/common/kscheme.h"
#include "game/kernel/common/memory_layout.h"
#include "game/kernel/jak1/klisten.h"
#include "game/kernel/jak1/kscheme.h"
#include "goalc/c_backend/runtime/goal2c_rt.h"

#if defined(__aarch64__) && !defined(_WIN32)
#define GOAL2C_MIXED_SUPPORTED 1
#include <csignal>
#include <dlfcn.h>
#include <unistd.h>

extern "C" {
// GOAL -> C. Entered by `br x9` from an entry stub with x8 = C function, x10 = &g_pp.
void g2c_arg_call() asm("g2c_arg_call");
void g2c_q_call() asm("g2c_q_call");
// C -> GOAL. func and pad are executable addresses; off is the data base, exec the exec base.
u64 g2c_call_goal8(void* func,
                   const u64* args,
                   u64 pp,
                   u64 st,
                   void* off,
                   u64* pp_out,
                   void* exec,
                   void* pad) asm("g2c_call_goal8");
u64 g2c_call_goal_q(void* func, void* block, u64 pp, u64 st, void* off, void* exec, void* pad) asm(
    "g2c_call_goal_q");
}

asm(R"(
  .text
  .p2align 2
  .globl g2c_arg_call
g2c_arg_call:
  stp x29, x30, [sp, #-32]!
  mov x29, sp
  str x10, [sp, #16]
  str x20, [x10]
  blr x8
  ldr x10, [sp, #16]
  ldr x20, [x10]
  ldp x29, x30, [sp], #32
  ret

  // frame: [0,16) qret, [16,144) q1..q8, [144,208) x0..x7, [208] x10
  .p2align 2
  .globl g2c_q_call
g2c_q_call:
  stp x29, x30, [sp, #-16]!
  mov x29, sp
  sub sp, sp, #224
  str x10, [sp, #208]
  str x20, [x10]
  stp x0, x1, [sp, #144]
  stp x2, x3, [sp, #160]
  stp x4, x5, [sp, #176]
  stp x6, x7, [sp, #192]
  stp q1, q2, [sp, #16]
  stp q3, q4, [sp, #48]
  stp q5, q6, [sp, #80]
  stp q7, q8, [sp, #112]
  add x0, sp, #144
  add x1, sp, #16
  mov x2, sp
  blr x8
  ldr q0, [sp]
  ldr x10, [sp, #208]
  ldr x20, [x10]
  add sp, sp, #224
  ldp x29, x30, [sp], #16
  ret

  // x0 func, x1 args[8], x2 pp, x3 st, x4 off, x5 pp_out, x6 exec, x7 pad
  .p2align 2
  .globl g2c_call_goal8
g2c_call_goal8:
  stp x29, x30, [sp, #-16]!
  mov x29, sp
  stp x20, x21, [sp, #-16]!
  stp x22, x27, [sp, #-16]!
  stp x5, x19, [sp, #-16]!
  sub sp, sp, #128
  stp q8, q9, [sp]
  stp q10, q11, [sp, #32]
  stp q12, q13, [sp, #64]
  stp q14, q15, [sp, #96]
  mov x20, x2
  mov x21, x3
  mov x22, x4
  mov x27, x6
  mov x16, x0
  mov x17, x7
  ldp x2, x3, [x1, #16]
  ldp x4, x5, [x1, #32]
  ldp x6, x7, [x1, #48]
  ldp x0, x1, [x1]
  blr x17
  ldp q8, q9, [sp]
  ldp q10, q11, [sp, #32]
  ldp q12, q13, [sp, #64]
  ldp q14, q15, [sp, #96]
  add sp, sp, #128
  ldp x5, x19, [sp], #16
  str x20, [x5]
  ldp x22, x27, [sp], #16
  ldp x20, x21, [sp], #16
  ldp x29, x30, [sp], #16
  ret

  // x0 func, x1 block {u64 g[8]; q[8] at 64; qret at 192}, x2 pp, x3 st, x4 off, x5 exec, x6 pad
  .p2align 2
  .globl g2c_call_goal_q
g2c_call_goal_q:
  stp x29, x30, [sp, #-16]!
  mov x29, sp
  stp x20, x21, [sp, #-16]!
  stp x22, x27, [sp, #-16]!
  stp x19, x28, [sp, #-16]!
  sub sp, sp, #128
  stp q8, q9, [sp]
  stp q10, q11, [sp, #32]
  stp q12, q13, [sp, #64]
  stp q14, q15, [sp, #96]
  mov x19, x1
  mov x20, x2
  mov x21, x3
  mov x22, x4
  mov x27, x5
  mov x16, x0
  mov x17, x6
  ldp q1, q2, [x19, #64]
  ldp q3, q4, [x19, #96]
  ldp q5, q6, [x19, #128]
  ldp q7, q8, [x19, #160]
  ldp x0, x1, [x19]
  ldp x2, x3, [x19, #16]
  ldp x4, x5, [x19, #32]
  ldp x6, x7, [x19, #48]
  blr x17
  str q0, [x19, #192]
  ldp q8, q9, [sp]
  ldp q10, q11, [sp, #32]
  ldp q12, q13, [sp, #64]
  ldp q14, q15, [sp, #96]
  add sp, sp, #128
  ldp x19, x28, [sp], #16
  ldp x22, x27, [sp], #16
  ldp x20, x21, [sp], #16
  ldp x29, x30, [sp], #16
  ret
)");
#endif

namespace jak1 {
u64 method_set(u32 type_, u32 method_id, u32 method);
}

namespace goal2c_runtime {

namespace {

using namespace jak1_symbols;

// ---- C entry zone ----
// Function objects that enter C live in the unused gap between the end of the global heap and
// the debug heap, so the game's heap is the same as in an all-goalc run. Slots of 0x60 bytes:
// type tag at +16 and code at +20, so the function object (a basic) is at 4 mod 8 like goalc's.
// The first slot holds a dummy symbol (value #f) at +0x10 and the C -> GOAL pad at +0x30.
constexpr u32 kEntryZoneStart = 0x4e00000;
constexpr u32 kEntryZoneEnd = DEBUG_HEAP_START;
constexpr u32 kEntrySlot = 0x60;
static_assert(kEntryZoneStart >= GLOBAL_HEAP_END, "the C entry zone overlaps the global heap");
constexpr u32 kDummySymbol = kEntryZoneStart + 0x10;
constexpr u32 kCallPad = kEntryZoneStart + 0x30;
u32 g_entry_next = kEntryZoneStart + kEntrySlot;

u32 symbol_value(const char* name) {
  auto sym = jak1::find_symbol_from_c(name);
  return sym.offset ? *Ptr<u32>(sym.offset).c() : 0;
}

//! The comma-separated list contains name.
bool in_list(const char* list, const std::string& name) {
  return list && ("," + std::string(list) + ",").find("," + name + ",") != std::string::npos;
}

// ---- deterministic runs (all platforms) ----
u64 g_fingerprint_frame = 0;  // frames since the runtime started
u64 g_vclock_in_frame = 0;    // virtual clock: ticks in the current frame
s64 g_script_start = -1;      // frame when *target* appeared
u32 g_jump_string = 0;        // GOAL string with the continue point's name
bool g_jump_done = false;
// level jump: from GOAL2C_JUMP / GOAL2C_JUMP_FRAME or a recording's "# jump <place> <n>"
std::string g_jump_name;
u64 g_jump_at = 600;
bool g_jump_env_read = false;
// progress applied after the jump (GOAL2C_PROGRESS=task,task / GOAL2C_CELLS=n, or a recording's
// "# progress ..." and "# cells n"): tasks with all their stages closed, and power cells
std::vector<int> g_progress_tasks;
int g_progress_cells = -1;

void jump_config_from_env() {
  if (g_jump_env_read) {
    return;
  }
  g_jump_env_read = true;
  if (const char* n = std::getenv("GOAL2C_JUMP"); n && *n) {
    g_jump_name = n;
    if (const char* f = std::getenv("GOAL2C_JUMP_FRAME"); f && *f) {
      g_jump_at = std::strtoull(f, nullptr, 10);
    }
    if (const char* p = std::getenv("GOAL2C_PROGRESS"); p && *p) {
      for (const char* c = p; *c;) {
        g_progress_tasks.push_back(std::atoi(c));
        while (*c && *c != ',') {
          c++;
        }
        if (*c == ',') {
          c++;
        }
      }
    }
    if (const char* c = std::getenv("GOAL2C_CELLS"); c && *c) {
      g_progress_cells = std::atoi(c);
    }
  }
}

#ifdef GOAL2C_MIXED_SUPPORTED

std::string g_loaded_path;  // the library loaded now ("" = none)
std::map<std::string, const g2c_file_info*> g_files;
std::map<std::string, int> g_replaced;  // object -> functions replaced in its last link
ObjectFileHeader* g_cur_ofh = nullptr;
std::string g_cur_obj;
// pp of the last GOAL -> C entry; host_call updates it with the pp a GOAL call ends with.
u64 g_pp = 0;

u8* call_pad() {
  return g_ee_main_mem_exec + kCallPad;
}

u32 host_symbol(const char* name) {
  // The symbol nearly always exists (the goalc object interned it when it linked). Interning it
  // here would allocate its string in the global heap, which then wouldn't match an all-goalc
  // run. It only happens with code from the debug segment, which isn't loaded without -debug:
  // those functions aren't installed, and get a dummy symbol (value #f).
  auto sym = jak1::find_symbol_from_c(name);
  if (sym.offset) {
    return sym.offset;
  }
  lg::debug("[goal2c] symbol {} doesn't exist: using the dummy", name);
  return kDummySymbol;
}

u32 host_static(const char* obj, int seg, int off) {
  if (!g_cur_ofh || g_cur_obj != obj || seg < 0 || seg >= N_SEG) {
    lg::error("[goal2c] static asked for outside its object's link: {} seg {} +{}", obj, seg, off);
    return 0;
  }
  return g_cur_ofh->code_infos[seg].offset + (u32)off;
}

u64 host_call(u32 fn, int nargs, const u64* args) {
  u64 a8[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  for (int i = 0; i < nargs && i < 8; i++) {
    a8[i] = args[i];
  }
  return g2c_call_goal8(g_ee_main_mem_exec + fn, a8, g_pp, s7.offset, g_ee_main_mem, &g_pp,
                        g_ee_main_mem_exec, call_pad());
}

struct alignas(16) QCallBlock {
  u64 g[8];
  g2c_q q[8];
  g2c_q ret;
};
static_assert(offsetof(QCallBlock, q) == 64 && offsetof(QCallBlock, ret) == 192,
              "QCallBlock: offsets used by g2c_call_goal_q");

u64 host_call_q(u32 fn, const u64* g8, const void* q8, void* qret) {
  QCallBlock b;
  memcpy(b.g, g8, sizeof(b.g));
  if (q8) {
    memcpy(b.q, q8, sizeof(b.q));
  } else {
    memset(b.q, 0, sizeof(b.q));
  }
  memset(&b.ret, 0, sizeof(b.ret));
  u64 saved_pp = g_pp;
  u64 ret = g2c_call_goal_q(g_ee_main_mem_exec + fn, &b, saved_pp, s7.offset, g_ee_main_mem,
                            g_ee_main_mem_exec, call_pad());
  g_pp = saved_pp;
  memcpy(qret, &b.ret, sizeof(b.ret));
  return ret;
}

void put_u32(u8* code, int* off, u32 instr) {
  memcpy(code + *off, &instr, 4);
  *off += 4;
}

constexpr u32 kBrX9 = 0xd61f0120;
constexpr u32 kBrX16 = 0xd61f0200;

enum class Entry { ARGS, Q };

//! A GOAL function object that enters C function fn (see the file comment).
u32 make_c_entry(void* fn, Entry kind) {
  if (g_entry_next + kEntrySlot > kEntryZoneEnd) {
    lg::die("[goal2c] the C entry zone is full (0x{:x}..0x{:x})", kEntryZoneStart, kEntryZoneEnd);
  }
  u32 slot = g_entry_next;
  g_entry_next += kEntrySlot;
  memset(Ptr<u8>(slot).c(), 0, kEntrySlot);
  *Ptr<u32>(slot + 16).c() = *(s7 + FIX_SYM_FUNCTION_TYPE);
  auto mem = Ptr<u8>(slot + 20);
  u8* code = mem.c();
  int off = 0;
  off += emit_arm64_mov64(code + off, 8, (u64)fn);
  off += emit_arm64_mov64(code + off, 10, (u64)&g_pp);
  off += emit_arm64_mov64(code + off, 9, kind == Entry::Q ? (u64)&g2c_q_call : (u64)&g2c_arg_call);
  put_u32(code, &off, kBrX9);
  ASSERT(20 + off <= (int)kEntrySlot);
  flush_icache_goal(mem.offset, off);
  return mem.offset;
}

//! Where a crash happened, relative to the goal2c library (for atos/addr2line) or GOAL memory.
struct sigaction g_prev_segv;
void describe_addr(u64 a, char* buf, size_t n) {
  Dl_info d{};
  u64 mem = (u64)g_ee_main_mem_exec;
  if (a >= mem && a < mem + EE_MAIN_MEM_SIZE) {
    snprintf(buf, n, "GOAL 0x%llx", (unsigned long long)(a - mem));
  } else if (dladdr((void*)a, &d) && d.dli_fname) {
    snprintf(buf, n, "%s + 0x%lx (%s)", d.dli_fname, (unsigned long)((u8*)a - (u8*)d.dli_fbase),
             d.dli_sname ? d.dli_sname : "?");
  } else {
    snprintf(buf, n, "%p", (void*)a);
  }
}

void segv_handler(int sig, siginfo_t* info, void* vctx) {
  auto* uc = (ucontext_t*)vctx;
#ifdef __APPLE__
  u64 pc = uc->uc_mcontext->__ss.__pc;
  u64 lr = uc->uc_mcontext->__ss.__lr;
  u64 x20 = uc->uc_mcontext->__ss.__x[20];
#else
  u64 pc = uc->uc_mcontext.pc;
  u64 lr = uc->uc_mcontext.regs[30];
  u64 x20 = uc->uc_mcontext.regs[20];
#endif
  char where[512], from[512], buf[1200];
  describe_addr(pc, where, sizeof(where));
  describe_addr(lr, from, sizeof(from));
  int n =
      snprintf(buf, sizeof(buf), "[goal2c] signal %d at %s, address %p, lr %s, x20 (pp) 0x%llx\n",
               sig, where, info->si_addr, from, (unsigned long long)x20);
  if (n > 0) {
    (void)!write(2, buf, (size_t)n);
  }
  sigaction(sig, &g_prev_segv, nullptr);
  raise(sig);
}

void install_segv_handler() {
  struct sigaction sa {};
  sa.sa_sigaction = segv_handler;
  sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, &g_prev_segv);
  sigaction(SIGBUS, &sa, nullptr);
}

//! Loads GOAL2C_LIB if it changed. Without it, mixed mode is off (the tests start several
//! runtimes in one process, with and without goal2c).
void update_library() {
  const char* path = std::getenv("GOAL2C_LIB");
  std::string want = path ? path : "";
  if (want == g_loaded_path) {
    return;
  }
  g_files.clear();
  g_replaced.clear();
  g_loaded_path = want;
  if (want.empty()) {
    return;
  }
  void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!lib) {
    lg::error("[goal2c] couldn't load {}: {}", path, dlerror());
    return;
  }
  auto init = (g2c_init_fn)dlsym(lib, "g2c_init");
  if (!init) {
    lg::error("[goal2c] {} doesn't export g2c_init", path);
    return;
  }
  static g2c_host host;
  host.mem = g_ee_main_mem;
  host.symbol = host_symbol;
  host.static_addr = host_static;
  host.call = host_call;
  host.pp = &g_pp;
  host.call_q = host_call_q;
  for (auto files = init(&host); *files; files++) {
    g_files[(*files)->obj_name] = *files;
  }
  install_segv_handler();
  lg::info("[goal2c] mixed mode: {} with {} translated files", path, g_files.size());
}

//! "(method 3 rgba)" -> (3, "rgba")
bool parse_method(const std::string& name, int* id, std::string* type) {
  if (name.rfind("(method ", 0) != 0 || name.back() != ')') {
    return false;
  }
  auto rest = name.substr(8, name.size() - 9);
  auto space = rest.find(' ');
  if (space == std::string::npos) {
    return false;
  }
  *id = std::atoi(rest.substr(0, space).c_str());
  *type = rest.substr(space + 1);
  return true;
}

//! Sets up the entry zone when a new runtime starts (the tests start several in one process).
void reset_entry_zone() {
  g_entry_next = kEntryZoneStart + kEntrySlot;
  memset(Ptr<u8>(kEntryZoneStart).c(), 0, kEntrySlot);
  *Ptr<u32>(kDummySymbol).c() = s7.offset;  // value #f
  // C -> GOAL pad: stp x29, x30, [sp, #-16]! ; blr x16 ; ldp x29, x30, [sp], #16 ; ret
  u8* pad = Ptr<u8>(kCallPad).c();
  int off = 0;
  put_u32(pad, &off, 0xa9bf7bfd);
  put_u32(pad, &off, 0xd63f0200);
  put_u32(pad, &off, 0xa8c17bfd);
  put_u32(pad, &off, 0xd65f03c0);
  flush_icache_goal(kCallPad, off);
}

void replace_functions(const std::string& obj, ObjectFileHeader* ofh) {
  auto it = g_files.find(obj);
  if (it == g_files.end()) {
    return;
  }
  const g2c_file_info* info = it->second;

  // The loaded object must be the one that was translated. The debug segment is only loaded with
  // -debug: if it's missing (size 0), it isn't compared (its statics won't exist).
  for (int seg = 0; seg < N_SEG; seg++) {
    if (seg == DEBUG_SEGMENT && ofh->code_infos[seg].size == 0) {
      continue;
    }
    if (ofh->code_infos[seg].size != info->seg_sizes[seg]) {
      lg::warn(
          "[goal2c] {}: the loaded object differs from the translated one (segment {}: {} vs {} "
          "bytes); it stays in goalc code",
          obj, seg, ofh->code_infos[seg].size, info->seg_sizes[seg]);
      return;
    }
  }

  g_cur_ofh = ofh;
  g_cur_obj = obj;
  info->link();
  g_cur_ofh = nullptr;

  static const char* keep_goal = std::getenv("GOAL2C_FN_GOAL");  // diagnosis: name,name
  const u32 function_type = *(s7 + FIX_SYM_FUNCTION_TYPE);
  int replaced = 0, skipped = 0, patched = 0, kept_pp = 0;
  for (auto* e = info->funcs; e->name; e++) {
    std::string name = e->name;
    if (in_list(keep_goal, name)) {
      skipped++;
      continue;
    }
    if (e->flags & G2C_FN_WRITES_PP) {
      kept_pp++;  // suspend / with-proc: needs the native suspend, not ported to arm64 yet
      continue;
    }
    if (e->seg == DEBUG_SEGMENT && ofh->code_infos[DEBUG_SEGMENT].size == 0) {
      skipped++;  // the debug segment isn't loaded (no -debug): the function doesn't exist
      continue;
    }
    // AAPCS64 passes the 8 GOAL argument registers like GOAL does, so fn_arr isn't needed here
    Entry kind = e->fn_q ? Entry::Q : Entry::ARGS;
    void* fn = e->fn_q ? e->fn_q : e->fn;
    int method_id;
    std::string type_name;
    bool installed = false;
    if (parse_method(name, &method_id, &type_name)) {
      u32 type = symbol_value(type_name.c_str());
      if (type) {
        jak1::method_set(type, method_id, make_c_entry(fn, kind));
        installed = true;
      } else {
        lg::warn("[goal2c] {}: type {} isn't defined, {} isn't replaced", obj, type_name, name);
      }
    } else if (auto fsym = jak1::find_symbol_from_c(name.c_str()); fsym.offset) {
      // (find, not intern: no symbols or strings are created in the heap)
      u32* value = Ptr<u32>(fsym.offset).c();
      // only if the top level left a function there
      if (*value != 0 && *Ptr<u32>(*value - 4).c() == function_type) {
        *value = make_c_entry(fn, kind);
        installed = true;
      }
    }
    if (installed) {
      replaced++;
      continue;
    }
    // Without a symbol or method (lambdas: states, behaviors...): patch goalc's code in place
    // with  movz/movk x16, entry ; br x16  (20 bytes). Whoever has the function's address (states,
    // other functions, C code through mov-fa) then enters the C.
    if (e->seg >= 0 && e->seg < N_SEG && e->length >= 20 && ofh->code_infos[e->seg].size != 0) {
      u32 entry = make_c_entry(fn, kind);
      u32 at = ofh->code_infos[e->seg].offset + (u32)e->offset;
      u8* code = Ptr<u8>(at).c();
      int off = emit_arm64_mov64(code, 16, (u64)(g_ee_main_mem_exec + entry));
      put_u32(code, &off, kBrX16);
      flush_icache_goal(at, off);
      replaced++;
      patched++;
      continue;
    }
    lg::debug("[goal2c] {}: {} has no symbol or method and can't be patched", obj, name);
    skipped++;
  }
  g_replaced[obj] = replaced;
  lg::info(
      "[goal2c] {}: {} functions in C ({} patched in place), {} stay in goalc code ({} write pp)",
      obj, replaced, patched, skipped + kept_pp, kept_pp);
}

#endif  // GOAL2C_MIXED_SUPPORTED

}  // namespace

void after_link_jak1(const char* object_name, ObjectFileHeader* ofh) {
  std::string obj = object_name;
  auto slash = obj.find_last_of("/\\");
  if (slash != std::string::npos) {
    obj = obj.substr(slash + 1);
  }
  if (obj == "gcommon") {
    // the kernel's first object: a new runtime starts (the tests start several)
    g_fingerprint_frame = 0;
    g_vclock_in_frame = 0;
    g_script_start = -1;
    g_jump_done = false;
    g_jump_name.clear();
    g_jump_at = 600;
    g_progress_tasks.clear();
    g_progress_cells = -1;
    g_jump_env_read = false;
    det_sound_reset();
  }
#ifdef GOAL2C_MIXED_SUPPORTED
  update_library();
  if (obj == "gcommon") {
    reset_entry_zone();
  }
  if (!g_files.empty()) {
    replace_functions(obj, ofh);
  }
#else
  (void)ofh;
  static bool warned = false;
  const char* path = std::getenv("GOAL2C_LIB");
  if (path && *path && !warned) {
    warned = true;
    lg::warn("[goal2c] GOAL2C_LIB is ignored: mixed mode is only ported to arm64");
  }
#endif
}

int replaced_functions(const char* object_name) {
#ifdef GOAL2C_MIXED_SUPPORTED
  auto it = g_replaced.find(object_name);
  return it == g_replaced.end() ? 0 : it->second;
#else
  (void)object_name;
  return 0;
#endif
}

namespace {
constexpr u64 kTicksPerFrame = 300000000ULL / 60;  // __read-ee-timer: 300 MHz

//! In a copy of GIF packets, zeroes the fields the GS ignores: the 4th word of STQ registers
//! (descriptor 0x2) in PACKED mode.
void mask_gif_ignored(u8* data, u32 size) {
  u32 off = 0;
  while (off + 16 <= size) {
    u64 lo, hi;
    memcpy(&lo, data + off, 8);
    memcpy(&hi, data + off + 8, 8);
    off += 16;
    u32 nloop = lo & 0x7fff;
    u32 flg = (lo >> 58) & 3;
    u32 nreg = (lo >> 60) & 0xf;
    if (nreg == 0) {
      nreg = 16;
    }
    if (flg == 0) {  // PACKED: nloop * nreg qwords
      for (u32 l = 0; l < nloop; l++) {
        for (u32 r = 0; r < nreg; r++) {
          if (off + 16 > size) {
            return;
          }
          u32 desc = (hi >> (4 * r)) & 0xf;
          if (desc == 0x2) {
            memset(data + off + 12, 0, 4);
          }
          off += 16;
        }
      }
    } else if (flg == 1) {  // REGLIST: nloop * nreg 64-bit words, 128-bit aligned
      off += ((nloop * nreg * 8) + 15) & ~15u;
    } else {  // IMAGE / disabled: nloop qwords
      off += nloop * 16;
    }
  }
}

//! In UNPACK V4-32 data: zeroes the 4th word of qwords whose 3rd is 1.0f (S, T, Q=1 vectors the
//! VU uses as STQ). GOAL builds them with a scalar move into a register whose other lanes are
//! undefined, so they differ between backends without changing the image.
void mask_unpack_stq_w(u8* data, u32 size) {
  for (u32 off = 0; off + 16 <= size; off += 16) {
    u32 z;
    memcpy(&z, data + off + 8, 4);
    if (z == 0x3f800000) {
      memset(data + off + 12, 0, 4);
    }
  }
}

// ---- pad scripts (GOAL2C_REPLAY / GOAL2C_RECORD) ----
// One line per run of frames with the same input:
//   <frames> <buttons> <lx> <ly> [<rx> <ry> [<pressure x12>]]
// and control lines: "# sync <t> <x> <y> <z>" (Jak's position at frame t, as hex float bits; "-"
// without *target*), "# no-repeat" (after the end, the pad rests), "# jump <place> <frame>",
// "# progress <task>...", "# cells <n>".
struct PadStep {
  u64 from, to;  // [from, to) in frames since *target* exists
  u16 buttons;
  u8 lx, ly, rx, ry;
  u8 press[12];
};
struct SyncPoint {
  u64 t;
  bool has_target;
  u32 x, y, z;
};
std::vector<PadStep> g_script;
std::vector<SyncPoint> g_sync;
size_t g_sync_next = 0;
u64 g_script_len = 0;
bool g_script_repeat = true;
bool g_script_loaded = false;
int g_sync_ok = 0, g_sync_bad = 0;

const char* kButtonNames[16] = {"select",   "l3",     "r3", "start", "up", "right",
                                "down",     "left",   "l2", "r2",    "l1", "r1",
                                "triangle", "circle", "x",  "square"};

u16 parse_buttons(const std::string& txt) {
  u16 b = 0;
  size_t pos = 0;
  while (pos <= txt.size()) {
    size_t end = txt.find('+', pos);
    std::string name = txt.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    for (int i = 0; i < 16; i++) {
      if (name == kButtonNames[i]) {
        b |= (u16)(1 << i);
      }
    }
    if (end == std::string::npos) {
      break;
    }
    pos = end + 1;
  }
  return b;
}

std::string format_buttons(u16 b) {
  std::string out;
  for (int i = 0; i < 16; i++) {
    if (b & (1 << i)) {
      out += (out.empty() ? "" : "+") + std::string(kButtonNames[i]);
    }
  }
  return out.empty() ? "-" : out;
}

void load_script(const char* path) {
  g_script.clear();
  g_sync.clear();
  g_sync_next = 0;
  g_script_len = 0;
  g_script_repeat = true;
  FILE* f = fopen(path, "r");
  if (!f) {
    lg::die("[replay] can't read {}", path);
  }
  char line[512];
  while (fgets(line, sizeof(line), f)) {
    if (line[0] == '#') {
      unsigned long long t;
      unsigned x, y, z;
      char dash[4];
      if (sscanf(line, "# sync %llu %x %x %x", &t, &x, &y, &z) == 4) {
        g_sync.push_back({t, true, x, y, z});
      } else if (sscanf(line, "# sync %llu %1s", &t, dash) == 2 && dash[0] == '-') {
        g_sync.push_back({t, false, 0, 0, 0});
      } else if (strncmp(line, "# no-repeat", 11) == 0) {
        g_script_repeat = false;
      } else if (strncmp(line, "# jump ", 7) == 0) {
        char place[64];
        unsigned long long at = 600;
        jump_config_from_env();
        if (g_jump_name.empty() && sscanf(line, "# jump %63s %llu", place, &at) >= 1) {
          g_jump_name = place;  // the recording starts in a level: repeat the jump
          g_jump_at = at;
        }
      } else if (strncmp(line, "# progress", 10) == 0) {
        g_progress_tasks.clear();
        for (const char* c = line + 10; *c;) {
          while (*c == ' ') {
            c++;
          }
          if (*c < '0' || *c > '9') {
            break;
          }
          g_progress_tasks.push_back(std::atoi(c));
          while (*c >= '0' && *c <= '9') {
            c++;
          }
        }
      } else if (strncmp(line, "# cells ", 8) == 0) {
        g_progress_cells = std::atoi(line + 8);
      }
      continue;
    }
    unsigned long long dur;
    char buttons[160];
    unsigned v[16];
    int n = sscanf(line, "%llu %159s %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u", &dur,
                   buttons, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9],
                   &v[10], &v[11], &v[12], &v[13], &v[14], &v[15]);
    if (n < 4) {
      continue;
    }
    PadStep st{};
    st.from = g_script_len;
    st.to = g_script_len + dur;
    st.buttons = parse_buttons(buttons);
    st.lx = (u8)v[0];
    st.ly = (u8)v[1];
    st.rx = n >= 6 ? (u8)v[2] : 128;
    st.ry = n >= 6 ? (u8)v[3] : 128;
    for (int i = 0; i < 12; i++) {
      st.press[i] = n >= 18 ? (u8)v[4 + i] : 0;
    }
    g_script.push_back(st);
    g_script_len += dur;
  }
  fclose(f);
  lg::info("[replay] {}: {} steps, {} frames, {} sync points{}", path, g_script.size(),
           g_script_len, g_sync.size(), g_script_repeat ? " (repeats)" : "");
}

//! Jak's position (trans of *target*'s root), as bits; false without *target*.
bool target_pos(u32 out[3]) {
  u32 proc = symbol_value("*target*");
  if (proc == (u32)s7.offset || proc == 0) {
    return false;
  }
  u32 root = *Ptr<u32>(proc - 4 + 112).c();  // process-drawable root (trsqv)
  if (root == 0 || root == (u32)s7.offset) {
    return false;
  }
  for (int i = 0; i < 3; i++) {
    out[i] = *Ptr<u32>(root - 4 + 16 + 4 * i).c();  // trs trans
  }
  return true;
}

bool target_exists() {
  u32 value = symbol_value("*target*");
  return value != (u32)s7.offset && value != 0;
}

FILE* g_rec_pad = nullptr;
PadStep g_rec_cur{};
bool g_rec_have = false;
u64 g_rec_last_frame = ~0ULL;

void rec_flush_step() {
  if (!g_rec_have || !g_rec_pad) {
    return;
  }
  auto& st = g_rec_cur;
  fprintf(g_rec_pad, "%llu %s %u %u %u %u", (unsigned long long)(st.to - st.from),
          format_buttons(st.buttons).c_str(), st.lx, st.ly, st.rx, st.ry);
  for (int i = 0; i < 12; i++) {
    fprintf(g_rec_pad, " %u", st.press[i]);
  }
  fprintf(g_rec_pad, "\n");
  fflush(g_rec_pad);
}

void record_pad(const CPadInfo* pad, u64 t) {
  if (t == g_rec_last_frame) {
    return;  // one sample a frame
  }
  g_rec_last_frame = t;
  PadStep st{};
  bool connected = (pad->valid & 0x80) == 0;
  st.buttons = connected ? pad->button0 : 0;
  st.lx = connected ? pad->leftx : 128;
  st.ly = connected ? pad->lefty : 128;
  st.rx = connected ? pad->rightx : 128;
  st.ry = connected ? pad->righty : 128;
  for (int i = 0; i < 12; i++) {
    st.press[i] = connected ? pad->abutton[i] : 0;
  }
  bool same = g_rec_have && st.buttons == g_rec_cur.buttons && st.lx == g_rec_cur.lx &&
              st.ly == g_rec_cur.ly && st.rx == g_rec_cur.rx && st.ry == g_rec_cur.ry &&
              memcmp(st.press, g_rec_cur.press, 12) == 0;
  if (same) {
    g_rec_cur.to = t + 1;
  } else {
    rec_flush_step();
    st.from = t;
    st.to = t + 1;
    g_rec_cur = st;
    g_rec_have = true;
  }
  if (t % 60 == 0) {  // a sync point every second of game time
    rec_flush_step();
    g_rec_have = false;
    u32 p[3];
    if (target_pos(p)) {
      fprintf(g_rec_pad, "# sync %llu %08x %08x %08x\n", (unsigned long long)t, p[0], p[1], p[2]);
    } else {
      fprintf(g_rec_pad, "# sync %llu -\n", (unsigned long long)t);
    }
    fflush(g_rec_pad);
  }
}

void record_pad_to(const char* path, const CPadInfo* pad, u64 t) {
  if (!g_rec_pad) {
    g_rec_pad = fopen(path, "w");
    if (!g_rec_pad) {
      lg::die("[record] can't write {}", path);
    }
    fprintf(g_rec_pad,
            "# goal2c pad recording (GOAL2C_RECORD).\n"
            "# frames buttons lx ly rx ry pressure x12; # sync = Jak's position.\n"
            "# no-repeat\n");
    jump_config_from_env();
    if (!g_jump_name.empty()) {
      fprintf(g_rec_pad, "# jump %s %llu\n", g_jump_name.c_str(), (unsigned long long)g_jump_at);
      if (!g_progress_tasks.empty()) {
        fprintf(g_rec_pad, "# progress");
        for (int task : g_progress_tasks) {
          fprintf(g_rec_pad, " %d", task);
        }
        fprintf(g_rec_pad, "\n");
      }
      if (g_progress_cells >= 0) {
        fprintf(g_rec_pad, "# cells %d\n", g_progress_cells);
      }
    }
    lg::info("[record] recording pad 0 to {}", path);
  }
  record_pad(pad, t);
}

#ifdef GOAL2C_MIXED_SUPPORTED
u64 call_goal_fn(u32 fn, u64 a, u64 b) {
  u64 args[2] = {a, b};
  return host_call(fn, 2, args);
}

//! Runs in the listener's process, as a REPL form would: (start 'play <continue point>).
//! Entered through a C entry, so pp is the listener's process, as for a REPL form.
u64 jump_fn() {
  const char* name = g_jump_name.c_str();
  u32 gi = symbol_value("*game-info*");
  u32 start = symbol_value("start");
  auto play = jak1::find_symbol_from_c("play");
  if (!*name || !gi || !start || !play.offset) {
    lg::error("[jump] *game-info*, start or 'play is missing");
    return s7.offset;
  }
  u32 gi_type = *Ptr<u32>(gi - 4).c();
  u32 get_cont = Ptr<jak1::Type>(gi_type)->get_method(18).offset;  // get-continue-by-name
  u64 cont = call_goal_fn(get_cont, gi, g_jump_string);
  if ((u32)cont == (u32)s7.offset || (u32)cont == 0) {
    lg::error("[jump] unknown continue point {}", name);
    return s7.offset;
  }
  lg::info("[jump] frame {}: (start 'play {})", g_fingerprint_frame, name);
  u64 ret = call_goal_fn(start, play.offset, cont);
  // progress the level's mechanics need (flut flut, zoomer...)
  u32 close_task = symbol_value("close-specific-task!");
  for (int task : g_progress_tasks) {
    for (u64 status = 2; status <= 7; status++) {  // need-hint .. need-resolution
      call_goal_fn(close_task, (u64)task, status);
    }
  }
  if (g_progress_cells >= 0) {
    *Ptr<float>(gi - 4 + 96).c() = (float)g_progress_cells;  // game-info fuel
  }
  if (!g_progress_tasks.empty() || g_progress_cells >= 0) {
    lg::info("[jump] progress: {} tasks closed, {} cells", g_progress_tasks.size(),
             g_progress_cells);
  }
  return ret;
}
#endif
}  // namespace

bool virtual_ee_timer(unsigned long long* ticks) {
  if (!deterministic_mode()) {
    return false;
  }
  // 100 ticks (1/3 of a microsecond) a read, without reaching the next frame
  if (g_vclock_in_frame + 100 < kTicksPerFrame) {
    g_vclock_in_frame += 100;
  }
  *ticks = g_fingerprint_frame * kTicksPerFrame + g_vclock_in_frame;
  return true;
}

void before_kernel_dispatch() {
  jump_config_from_env();
  if (g_jump_name.empty() || g_jump_done || !deterministic_mode()) {
    return;
  }
  const char* name = g_jump_name.c_str();
  if (g_script_start < 0) {  // without a script: the frame Jak appears
    if (!target_exists()) {
      return;
    }
    g_script_start = (s64)g_fingerprint_frame;
  }
  if (g_fingerprint_frame < (u64)g_script_start + g_jump_at) {
    return;
  }
  g_jump_done = true;
#ifdef GOAL2C_MIXED_SUPPORTED
  // The name as a GOAL string in the entry zone (outside the heap), as a basic at 4 mod 8.
  size_t len = std::min<size_t>(strlen(name), 0xf0);
  u32 slot = g_entry_next;
  g_entry_next += 2 * kEntrySlot + 0x100;
  memset(Ptr<u8>(slot).c(), 0, 0x110);
  *Ptr<u32>(slot + 16).c() = *(s7 + FIX_SYM_STRING_TYPE);
  *Ptr<u32>(slot + 20).c() = (u32)len;
  memcpy(Ptr<u8>(slot + 24).c(), name, len);
  g_jump_string = slot + 20;
  // as a REPL message: the kernel runs it in the listener's process
  jak1::ListenerFunction->value = make_c_entry((void*)jump_fn, Entry::ARGS);
#else
  lg::error("[jump] GOAL2C_JUMP needs the goal2c trampolines, only ported to arm64");
#endif
}

bool deterministic_mode() {
  static const bool on =
      std::getenv("GOAL2C_FINGERPRINT") != nullptr || std::getenv("GOAL2C_RECORD") != nullptr;
  return on;
}

void scripted_pad(unsigned long long cpad_info) {
  static const char* replay = std::getenv("GOAL2C_REPLAY");
  static const char* record = std::getenv("GOAL2C_RECORD");
  if (!deterministic_mode() || (!(replay && *replay) && !(record && *record))) {
    return;
  }
  auto pad = Ptr<CPadInfo>((u32)cpad_info).c();
  if (pad->number != 0) {
    return;
  }
  auto rest = [&] {
    pad->button0 = 0;
    pad->leftx = pad->lefty = pad->rightx = pad->righty = 128;
    memset(pad->abutton, 0, sizeof(pad->abutton));
  };
  if (g_script_start < 0) {
    if (!target_exists()) {
      if (replay && *replay) {  // replay: the pad rests until Jak exists
        pad->valid = 0;
        pad->status = 0x73;
        rest();
      }
      return;
    }
    g_script_start = (s64)g_fingerprint_frame;
    lg::info("[replay] starts at frame {}", g_fingerprint_frame);
  }
  u64 t = g_fingerprint_frame - (u64)g_script_start;
  // with a level jump: the pad rests until it's done (the game is still on the title)
  jump_config_from_env();
  const bool jump_pending = !g_jump_name.empty() && !g_jump_done;

  if (!(replay && *replay)) {  // only recording: the real pad
    if (jump_pending) {
      rest();
    }
    record_pad_to(record, pad, t);
    return;
  }
  if (!g_script_loaded) {
    load_script(replay);
    g_script_loaded = true;
  }
  // sync check: Jak's position must be the recorded one, bit for bit
  while (g_sync_next < g_sync.size() && g_sync[g_sync_next].t < t) {
    g_sync_next++;
  }
  if (g_sync_next < g_sync.size() && g_sync[g_sync_next].t == t) {
    auto& sp = g_sync[g_sync_next++];
    u32 p[3];
    bool has = target_pos(p);
    bool ok = has == sp.has_target && (!has || (p[0] == sp.x && p[1] == sp.y && p[2] == sp.z));
    if (ok) {
      g_sync_ok++;
    } else if (g_sync_bad++ == 0) {
      lg::warn(
          "[replay] OUT OF SYNC at t={}: Jak at {:08x} {:08x} {:08x}, recorded {:08x} {:08x} "
          "{:08x}",
          t, has ? p[0] : 0, has ? p[1] : 0, has ? p[2] : 0, sp.x, sp.y, sp.z);
    }
    if (g_sync_next == g_sync.size() || g_sync_next % 60 == 0) {
      lg::info("[replay] sync: {} points ok, {} off", g_sync_ok, g_sync_bad);
    }
  }
  pad->valid = 0;
  pad->status = 0x73;
  rest();
  if (g_script_len != 0 && (g_script_repeat || t < g_script_len)) {
    u64 tt = t % g_script_len;
    for (auto& st : g_script) {
      if (tt >= st.from && tt < st.to) {
        pad->button0 = st.buttons;
        pad->leftx = st.lx;
        pad->lefty = st.ly;
        pad->rightx = st.rx;
        pad->righty = st.ry;
        memcpy(pad->abutton, st.press, 12);
        break;
      }
    }
  }
  if (jump_pending) {
    rest();
  }
  if (record && *record) {  // also record what was injected (to test recording headless)
    record_pad_to(record, pad, t);
  }
}

void frame_fingerprint(u32 chain) {
  static const bool enabled = std::getenv("GOAL2C_FINGERPRINT") != nullptr;
  det_sound_frame();  // deterministic mode: this frame's *sound-iop-info*
  if (!enabled) {
    if (deterministic_mode()) {  // recording: virtual clock and frame counter, without hashes
      g_vclock_in_frame = 0;
      g_fingerprint_frame++;
    }
    return;
  }
  g_vclock_in_frame = 0;
  // 64-bit FNV-1a over each transfer (VIF tag and data), following the chain. Two hashes: strict
  // (everything) and masked (without fields the hardware ignores and the original code leaves
  // uninitialized, see mask_gif_ignored / mask_unpack_stq_w).
  u64 h = 0xcbf29ce484222325ULL, hs = 0xcbf29ce484222325ULL;
  auto mix_one = [](u64& acc, const u8* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
      acc = (acc ^ p[i]) * 0x100000001b3ULL;
    }
  };
  // GOAL2C_FINGERPRINT_DUMP=<n>: write frame n (transfers in a row) to a file, to compare two
  // runs with cmp
  static const char* dump_env = std::getenv("GOAL2C_FINGERPRINT_DUMP");
  FILE* dump = nullptr;
  if (dump_env && (u64)std::atoll(dump_env) == g_fingerprint_frame) {
    static const char* tag = std::getenv("GOAL2C_LIB");
    auto path =
        fmt::format("fingerprint_{}_{}.bin", g_fingerprint_frame, tag && *tag ? "c" : "goalc");
    dump = fopen(path.c_str(), "wb");
    lg::info("[fingerprint] dump in {}", path);
  }
  // The processes' stack (*dram-stack*, 32 KB in the global heap). Some structures are made with
  // (new 'stack ...) and the DMA chain points to them there: when the chain is sent, the rest of
  // that area holds what later calls left (return addresses, C or goalc frames, temporaries).
  // Those bytes are masked; the strict hash includes them. The same for the desktop's fake
  // scratchpad stack (*fake-scratchpad-stack*: 64 KB, stack top at +32 KB; the low part is work
  // data and IS compared). No process runs when the chain is sent: both stacks are dead.
  struct Range {
    u32 lo, hi;
  };
  Range stacks[2] = {{0, 0}, {0, 0}};
  if (u32 arr = symbol_value("*dram-stack*")) {
    stacks[0] = {arr - 16, arr + 0x8000 + 16};
  }
  if (u32 base = symbol_value("*fake-scratchpad-stack*")) {
    stacks[1] = {base + 0x4000, base + 0x8000 + 16};
  }
  u64 stack_masked = 0;
  DmaFollower dma(g_ee_main_mem, chain);
  u64 transfers = 0, bytes = 0;
  std::vector<u8> masked;
  while (!dma.ended() && transfers < 2000000) {
    auto t = dma.read_and_advance();
    mix_one(h, (const u8*)&t.transferred_tag, 8);
    mix_one(hs, (const u8*)&t.transferred_tag, 8);
    mix_one(hs, t.data, t.size_bytes);
    // GIF packets (VIF DIRECT/DIRECTHL): zero the fields the GS ignores. The original code leaves
    // whatever was on the stack there ('stack-no-clear vectors).
    u32 vif1_cmd = (u32)(t.transferred_tag >> 56) & 0x7f;
    u32 d_lo = t.data_offset, d_hi = t.data_offset + t.size_bytes;
    bool in_stack = false;
    for (auto& r : stacks) {
      in_stack |= t.size_bytes && r.hi && d_lo < r.hi && d_hi > r.lo;
    }
    if (in_stack) {
      masked.assign(t.data, t.data + t.size_bytes);
      for (auto& r : stacks) {
        if (r.hi && d_lo < r.hi && d_hi > r.lo) {
          u32 from = std::max(d_lo, r.lo) - d_lo, to = std::min(d_hi, r.hi) - d_lo;
          memset(masked.data() + from, 0, to - from);
          stack_masked += to - from;
        }
      }
      mix_one(h, masked.data(), t.size_bytes);
    } else if ((vif1_cmd == 0x50 || vif1_cmd == 0x51) && t.size_bytes) {
      masked.assign(t.data, t.data + t.size_bytes);
      mask_gif_ignored(masked.data(), t.size_bytes);
      mix_one(h, masked.data(), t.size_bytes);
    } else if ((vif1_cmd & 0x6f) == 0x6c && t.size_bytes) {
      // UNPACK V4-32 to VU1: the same garbage in the w of (S, T, Q=1.0, w) vectors
      masked.assign(t.data, t.data + t.size_bytes);
      mask_unpack_stq_w(masked.data(), t.size_bytes);
      mix_one(h, masked.data(), t.size_bytes);
    } else {
      mix_one(h, t.data, t.size_bytes);
    }
    if (dump) {
      u32 hdr[4] = {(u32)transfers, t.data_offset, t.size_bytes, 0};
      fwrite(hdr, 4, 4, dump);
      fwrite(&t.transferred_tag, 8, 1, dump);
      fwrite(t.data, 1, t.size_bytes, dump);
    }
    transfers++;
    bytes += t.size_bytes;
  }
  if (dump) {
    fclose(dump);
  }
  lg::info("[fingerprint] {} {:016x} strict {:016x} ({} transfers, {} bytes, {} on stacks)",
           g_fingerprint_frame++, h, hs, transfers, bytes, stack_masked);
}

}  // namespace goal2c_runtime
