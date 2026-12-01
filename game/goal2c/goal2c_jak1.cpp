/*!
 * @file goal2c_jak1.cpp
 * goal2c mixed mode for Jak 1 and Jak 2, and the deterministic runs that check it. See
 * goal2c_jak1.h. What differs between the games is in Layout and the helpers after it.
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
 *   address). It saves q8-q15 whole, since GOAL only preserves their low 32 bits, and all of
 *   AAPCS64's callee-saved registers (x19-x28): a throw inside the call (go in a process's init,
 *   which throws to run-function-in-process's catch frame) unwinds C frames without restoring
 *   what they saved, and GOAL's catch only restores GOAL's saved registers (x19, x23-x26).
 * - 128-bit arguments (v1-v8) and return (v0): g2c_q_call stores x0-x7 and q1-q8 in arrays for
 *   the function's __q wrapper; g2c_call_goal_q loads them back.
 * - Statics: the C asks for (segment, offset); the segment base comes from the header of the
 *   object being linked. The same for the addresses of lambdas (mov-fa).
 * - Functions without a symbol or method (lambdas: states, anonymous behaviors): their goalc code
 *   is patched in place with a jump to the C entry (20 bytes, or 16 with a literal address).
 * - suspend: cpu-thread's thread-suspend and thread-resume are replaced with native ones that save
 *   the whole stack and register context outside the process, so C frames survive a suspension
 *   (see install_native_suspend). GOAL2C_SUSPEND_GOAL keeps GOAL's, and then the functions that
 *   write pp (suspend, with-proc) stay in goalc code.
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
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/common_types.h"
#include "common/dma/dma_chain_read.h"
#include "common/goal_constants.h"
#include "common/log/log.h"
#include "common/symbols.h"

#include "game/kernel/common/codegen.h"
#include "game/kernel/common/kernel_types.h"
#include "game/kernel/common/klink.h"
#include "game/kernel/common/kscheme.h"
#include "game/kernel/common/memory_layout.h"
#include "game/kernel/jak1/klisten.h"
#include "game/kernel/jak1/kscheme.h"
#include "game/kernel/jak2/klisten.h"
#include "game/kernel/jak2/kscheme.h"
#include "game/kernel/jak3/klisten.h"
#include "game/kernel/jak3/kscheme.h"
#include "game/runtime.h"
#include "goalc/c_backend/runtime/goal2c_rt.h"
#ifdef __vita__
#include "game/vita/vita_kernel.h"
#endif

#if defined(__aarch64__) && !defined(_WIN32)
#define GOAL2C_MIXED_SUPPORTED 1
#include <csignal>
#include <dlfcn.h>
#include <unistd.h>
#ifndef __APPLE__
#include <ucontext.h>
#endif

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
  stp x23, x24, [sp, #-16]!
  stp x25, x26, [sp, #-16]!
  stp x28, xzr, [sp, #-16]!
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
  ldp x28, xzr, [sp], #16
  ldp x25, x26, [sp], #16
  ldp x23, x24, [sp], #16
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
  stp x23, x24, [sp, #-16]!
  stp x25, x26, [sp, #-16]!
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
  ldp x25, x26, [sp], #16
  ldp x23, x24, [sp], #16
  ldp x19, x28, [sp], #16
  ldp x22, x27, [sp], #16
  ldp x20, x21, [sp], #16
  ldp x29, x30, [sp], #16
  ret
)");

// Native suspend and resume (see install_native_suspend). cpu-thread fields, from the thread's
// GOAL address t: process t+4, pc t+20, sp t+24, stack-top t+28, stack-size t+32, rreg[7] t+36,
// freg[8] t+92, stack (save area) t+124.
extern "C" {
void g2c_native_suspend() asm("g2c_native_suspend");
void g2c_native_resume() asm("g2c_native_resume");
// C++ halves: copy the stack out (returns the kernel's host sp) and back (returns 1 if a saved
// stack was restored, 0 for a thread that starts at pc)
u64 g2c_suspend_save(u64 thread, u64 sp, u64 pc) asm("g2c_suspend_save");
u64 g2c_resume_restore(u64 thread, u64 kernel_sp) asm("g2c_resume_restore");
}

asm(R"(
  // thread-suspend: x20 = thread, lr = where to resume (GOAL memory: GOAL code or the C -> GOAL
  // pad). The whole AAPCS64 callee-saved context goes on the process stack, which is then copied
  // out, so C frames on it survive; then back to the kernel as GOAL's suspend does.
  .text
  .p2align 2
  .globl g2c_native_suspend
g2c_native_suspend:
  stp x29, x30, [sp, #-16]!
  stp x27, x28, [sp, #-16]!
  stp x25, x26, [sp, #-16]!
  stp x23, x24, [sp, #-16]!
  stp x19, x22, [sp, #-16]!
  stp d14, d15, [sp, #-16]!
  stp d12, d13, [sp, #-16]!
  stp d10, d11, [sp, #-16]!
  stp d8, d9, [sp, #-16]!
  mov x0, x20
  mov x1, sp
  sub x2, x30, x27
  bl g2c_suspend_save
  mov sp, x0
  mov x20, #0
  ldr x26, [sp], #16
  ldr x25, [sp], #16
  ldr x24, [sp], #16
  ldr x23, [sp], #16
  ldr x19, [sp], #16
  ldr x30, [sp], #16
  ret

  // thread-resume: x0 = thread, called by the kernel. Saves the kernel context in GOAL's layout
  // (so return-from-thread works too) with a return address into this function, which then
  // restores what GOAL's layout leaves out (x27, x28, fp, d8-d15).
  .p2align 2
  .globl g2c_native_resume
g2c_native_resume:
  stp x29, x30, [sp, #-16]!
  stp x27, x28, [sp, #-16]!
  stp d14, d15, [sp, #-16]!
  stp d12, d13, [sp, #-16]!
  stp d10, d11, [sp, #-16]!
  stp d8, d9, [sp, #-16]!
  adr x9, 2f
  str x9, [sp, #-16]!
  str x19, [sp, #-16]!
  str x23, [sp, #-16]!
  str x24, [sp, #-16]!
  str x25, [sp, #-16]!
  str x26, [sp, #-16]!
  mov x20, x0
  mov x1, sp
  bl g2c_resume_restore
  add x11, x22, x20
  ldr w10, [x11, #24]
  add x10, x10, x22
  mov sp, x10
  cbz x0, 1f
  // a stack saved by g2c_native_suspend: pop its context and return to its caller
  ldp d8, d9, [sp], #16
  ldp d10, d11, [sp], #16
  ldp d12, d13, [sp], #16
  ldp d14, d15, [sp], #16
  ldp x19, x22, [sp], #16
  ldp x23, x24, [sp], #16
  ldp x25, x26, [sp], #16
  ldp x27, x28, [sp], #16
  ldp x29, x30, [sp], #16
  ldr w20, [x11, #4]
  ret
1:
  // a thread that starts (set-to-run): as GOAL's thread-resume
  ldur x19, [x11, #36]
  ldur x23, [x11, #44]
  ldur x24, [x11, #52]
  ldur x25, [x11, #60]
  ldur x26, [x11, #68]
  ldr s8, [x11, #92]
  ldr s9, [x11, #96]
  ldr s10, [x11, #100]
  ldr s11, [x11, #104]
  ldr s12, [x11, #108]
  ldr s13, [x11, #112]
  ldr s14, [x11, #116]
  ldr s15, [x11, #120]
  ldur x4, [x11, #76]
  ldur x5, [x11, #84]
  ldr w9, [x11, #20]
  add x9, x9, x27
  ldr w20, [x11, #4]
  br x9
2:
  // back in the kernel (suspend, return-from-thread): GOAL's layout is popped
  ldp d8, d9, [sp], #16
  ldp d10, d11, [sp], #16
  ldp d12, d13, [sp], #16
  ldp d14, d15, [sp], #16
  ldp x27, x28, [sp], #16
  ldp x29, x30, [sp], #16
  ret
)");

// The native kernel's primitives (GOAL2C_NATIVE_KERNEL, see install_native_kernel), for arm64:
// the same three the Vita runtime's ARMv7 kernel is built on (vk_save, vk_jump and
// vk_run_on_stack in game/vita/asm_funcs_armv7.S), so the design is checked here first. A
// context is AAPCS64's callee-saved state: x19-x30, sp and d8-d15.
struct G2cCtx {
  u64 x[12];  // x19-x30
  u64 sp;
  u64 d[8];
};
static_assert(sizeof(G2cCtx) == 168, "G2cCtx: layout used by g2c_ctx_save / g2c_ctx_jump");
extern "C" {
//! Saves the context and returns 0, like setjmp. g2c_ctx_jump returns from it again with value.
__attribute__((returns_twice)) int g2c_ctx_save(G2cCtx* ctx) asm("g2c_ctx_save");
//! Returns from the g2c_ctx_save that saved ctx, with value (1 if value is 0).
[[noreturn]] void g2c_ctx_jump(const G2cCtx* ctx, int value) asm("g2c_ctx_jump");
//! Moves to the stack that ends at sp (rounded down to 16) and calls fn(arg) there; fn must not
//! return. The old stack isn't touched after the move, so sp can be the top of this stack.
[[noreturn]] void g2c_run_on_stack(u8* sp, void (*fn)(u64), u64 arg) asm("g2c_run_on_stack");
}

asm(R"(
  .text
  .p2align 2
  .globl g2c_ctx_save
g2c_ctx_save:
  stp x19, x20, [x0, #0]
  stp x21, x22, [x0, #16]
  stp x23, x24, [x0, #32]
  stp x25, x26, [x0, #48]
  stp x27, x28, [x0, #64]
  stp x29, x30, [x0, #80]
  mov x9, sp
  str x9, [x0, #96]
  stp d8, d9, [x0, #104]
  stp d10, d11, [x0, #120]
  stp d12, d13, [x0, #136]
  stp d14, d15, [x0, #152]
  mov w0, #0
  ret

  .p2align 2
  .globl g2c_ctx_jump
g2c_ctx_jump:
  ldp x19, x20, [x0, #0]
  ldp x21, x22, [x0, #16]
  ldp x23, x24, [x0, #32]
  ldp x25, x26, [x0, #48]
  ldp x27, x28, [x0, #64]
  ldp x29, x30, [x0, #80]
  ldp d8, d9, [x0, #104]
  ldp d10, d11, [x0, #120]
  ldp d12, d13, [x0, #136]
  ldp d14, d15, [x0, #152]
  ldr x9, [x0, #96]
  mov sp, x9
  cmp w1, #0
  csinc w0, w1, wzr, ne
  ret

  .p2align 2
  .globl g2c_run_on_stack
g2c_run_on_stack:
  and x9, x0, #~15
  mov sp, x9
  mov x29, #0
  mov x30, #0
  mov x16, x1
  mov x0, x2
  blr x16
  brk #0
)");
#endif

namespace jak1 {
u64 method_set(u32 type_, u32 method_id, u32 method);
}
namespace jak2 {
u64 method_set(u32 type_, u32 method_id, u32 method);
}
namespace jak3 {
u64 method_set(u32 type_, u32 method_id, u32 method);
}

namespace goal2c_runtime {

namespace {

// ---- the game: Jak 1, Jak 2 or Jak 3 ----
// What differs between them here: symbols (a Jak 2 or 3 symbol's address is odd, and its value is
// the word before it), the symbol table's functions and fixed symbols, and the layout of the
// kernel's and the engine's types. Offsets are from the object (a basic's address), as goal_field
// reads them. Jak 3 follows Jak 2 except where g_jak3 says otherwise.
struct Layout {
  int sym_value_off;                       // a symbol's value, from the symbol's address
  int fix_function_type, fix_string_type;  // fixed symbols, from s7
  // process-tree: brother, child
  u32 tree_brother, tree_child;
  // process: status, pid, main-thread, top-thread, entity, state, next-state, heap-base, heap-cur,
  // stack-frame-top, and where a child type's fields start
  u32 proc_status, proc_pid, proc_main_thread, proc_top_thread, proc_entity, proc_state,
      proc_next_state, proc_heap_base, proc_heap_cur, proc_frame_top, proc_end;
  // process-drawable: root, skel, state-time
  u32 pd_root, pd_skel, pd_state_time;
  // PROCESS_STACK_SIZE: the part of *dram-stack* (DPROCESS_STACK_SIZE) processes run on
  u32 process_stack_size;
  // DPROCESS_STACK_SIZE: *dram-stack*'s size (its top is *kernel-dram-stack*)
  u32 dram_stack_size;
  // the fake scratchpad's stack (*fake-scratchpad-stack*): its top, and where the work data
  // below it ends
  u32 spad_stack_top, spad_stack_lo;
};
constexpr Layout kJak1Layout = {
    .sym_value_off = 0,
    .fix_function_type = jak1_symbols::FIX_SYM_FUNCTION_TYPE,
    .fix_string_type = jak1_symbols::FIX_SYM_STRING_TYPE,
    .tree_brother = 12,
    .tree_child = 16,
    .proc_status = 32,
    .proc_pid = 36,
    .proc_main_thread = 40,
    .proc_top_thread = 44,
    .proc_entity = 48,
    .proc_state = 52,
    .proc_next_state = 72,
    .proc_heap_base = 76,
    .proc_heap_cur = 84,
    .proc_frame_top = 88,
    .proc_end = 108,
    .pd_root = 108,
    .pd_skel = 120,
    .pd_state_time = 164,
    .process_stack_size = 0x6000,
    .dram_stack_size = 0x8000,
    .spad_stack_top = 0x8000,
    .spad_stack_lo = 0x4000,
};
constexpr Layout kJak2Layout = {
    .sym_value_off = -1,
    .fix_function_type = jak2_symbols::FIX_SYM_FUNCTION_TYPE,
    .fix_string_type = jak2_symbols::FIX_SYM_STRING_TYPE,
    .tree_brother = 16,
    .tree_child = 20,
    .proc_status = 36,
    .proc_pid = 40,
    .proc_main_thread = 44,
    .proc_top_thread = 48,
    .proc_entity = 52,
    .proc_state = 60,
    .proc_next_state = 64,
    .proc_heap_base = 92,
    .proc_heap_cur = 100,
    .proc_frame_top = 104,
    .proc_end = 124,
    .pd_root = 124,
    .pd_skel = 136,
    .pd_state_time = 188,
    .process_stack_size = 0x6000,  // gkernel-h.gc (raised from 0x4000 for goal2c)
    .dram_stack_size = 0x8000,
    .spad_stack_top = 0x8000,
    .spad_stack_lo = 0x4000,
};
// Jak 3: process has prev-state before next-state and state-stack after it
constexpr Layout kJak3Layout = {
    .sym_value_off = -1,
    .fix_function_type = jak3_symbols::FIX_SYM_FUNCTION_TYPE,
    .fix_string_type = jak3_symbols::FIX_SYM_STRING_TYPE,
    .tree_brother = 16,
    .tree_child = 20,
    .proc_status = 36,
    .proc_pid = 40,
    .proc_main_thread = 44,
    .proc_top_thread = 48,
    .proc_entity = 52,
    .proc_state = 60,
    .proc_next_state = 68,
    .proc_heap_base = 92,
    .proc_heap_cur = 100,
    .proc_frame_top = 104,
    .proc_end = 124,
    .pd_root = 124,
    .pd_skel = 136,
    .pd_state_time = 188,
    .process_stack_size = 0x8000,  // gkernel-h.gc (PC port)
    .dram_stack_size = 0x10000,
    .spad_stack_top = 0x20000,  // scratchpad-end: *fake-scratchpad-size* is 128 kB
    // a temporary thread's cpu-thread is at the top - PROCESS_STACK_SIZE there
    .spad_stack_lo = 0x18200,
};
const Layout* L = &kJak1Layout;
bool g_jak2 = false;  // Jak 2 or Jak 3: symbols, kernel and most engine types as Jak 2's
bool g_jak3 = false;

//! Picks the layout of the game that is starting (when its gcommon links).
void set_game() {
  g_jak3 = g_game_version == GameVersion::Jak3;
  g_jak2 = g_game_version == GameVersion::Jak2 || g_jak3;
  L = g_jak3 ? &kJak3Layout : g_jak2 ? &kJak2Layout : &kJak1Layout;
}

//! A symbol's address, or 0 if it doesn't exist (find, not intern: nothing is allocated).
u32 find_sym(const char* name) {
  if (g_jak3) {
    u32 a = jak3::find_symbol_from_c(0xffff, name).offset;
    return a > 1 ? a : 0;
  }
  if (g_jak2) {
    u32 a = jak2::find_symbol_from_c(name).offset;
    return a > 1 ? a : 0;
  }
  return jak1::find_symbol_from_c(name).offset;
}

//! A symbol's value, by the symbol's address.
u32& sym_value(u32 sym) {
  return *Ptr<u32>(sym + L->sym_value_off).c();
}

u32 fixed_sym_value(int fix) {
  return *Ptr<u32>(s7.offset + fix + L->sym_value_off).c();
}
u32 function_type() {
  return fixed_sym_value(L->fix_function_type);
}
u32 string_type() {
  return fixed_sym_value(L->fix_string_type);
}

//! A type's method (both games' types have the same layout).
u32 method_of(u32 type, int id) {
  return *Ptr<u32>(type + 16 + 4 * (u32)id).c();
}
//! Sets a type's method, and its children's that inherited it (the kernel's method-set!).
void set_method(u32 type, int id, u32 fn) {
  if (g_jak3) {
    jak3::method_set(type, (u32)id, fn);
  } else if (g_jak2) {
    jak2::method_set(type, (u32)id, fn);
  } else {
    jak1::method_set(type, (u32)id, fn);
  }
}
u32 type_parent(u32 type) {
  return *Ptr<u32>(type + 4).c();
}
u32 type_symbol(u32 type) {
  return *Ptr<u32>(type).c();
}
u32 type_size(u32 type) {
  return *Ptr<u16>(type + 8).c();
}
u32 type_heap_base(u32 type) {
  return *Ptr<u16>(type + 12).c();
}
//! A symbol's name, or null.
const char* symbol_name(u32 sym) {
  if (g_jak3) {
    auto str = jak3::sym_to_string(Ptr<Symbol4<u32>>(sym));
    return str.offset ? str->data() : nullptr;
  }
  if (g_jak2) {
    return jak2::symbol_name_cstr(*Ptr<Symbol4<u32>>(sym));
  }
  auto str = jak1::info(Ptr<jak1::Symbol>(sym))->str;
  return str.offset ? str->data() : nullptr;
}
//! *listener-function*'s value, which the kernel runs as a REPL message.
u32& listener_function() {
  if (g_jak3) {
    return jak3::ListenerFunction->value();
  }
  if (g_jak2) {
    return jak2::ListenerFunction->value();
  }
  return jak1::ListenerFunction->value;
}

// ---- C entry zone ----
// Function objects that enter C live in the unused gap between the end of the global heap and
// the debug heap, so the game's heap is the same as in an all-goalc run. Slots of 0x60 bytes:
// type tag at +16 and code at +20, so the function object (a basic) is at 4 mod 8 like goalc's.
// The first slot holds a dummy symbol (value #f) at +0x10 and the C -> GOAL pad at +0x30.
#ifdef __vita__
// GOAL memory is 64 MB on the Vita (common/goal_constants.h), so the desktop's zone (78 MB) is
// past its end: a level jump wrote there and Vita3K faulted. Only the jump uses the zone there (a
// string and a function object per jump), so it's 256 kB just past the global heap, under the
// kernel stack, which grows down from the top of GOAL memory.
constexpr u32 kEntryZoneStart = 0x3ec0000;
constexpr u32 kEntryZoneEnd = 0x3f00000;
static_assert(kEntryZoneEnd <= EE_MAIN_MEM_SIZE - 0x100000, "the C entry zone is in the stack");
#else
constexpr u32 kEntryZoneStart = 0x4e00000;
constexpr u32 kEntryZoneEnd = DEBUG_HEAP_START;
#endif
constexpr u32 kEntrySlot = 0x60;
static_assert(kEntryZoneStart >= GLOBAL_HEAP_END, "the C entry zone overlaps the global heap");
constexpr u32 kDummySymbol = kEntryZoneStart + 0x10;
constexpr u32 kCallPad = kEntryZoneStart + 0x30;
u32 g_entry_next = kEntryZoneStart + kEntrySlot;
// C entry -> the goalc function it replaced (the game-state fingerprint hashes the original, so
// a process field that holds a replaced function hashes the same in both runs)
std::unordered_map<u32, u32> g_entry_orig;

void scrub_dead_stack(u32 top, u32 sp);  // GOAL2C_SCRUB_STACK, below

//! a GOAL address that can point to an object (not 0, #f or past GOAL memory)
bool valid_goal(u32 a) {
  return a >= 0x1000 && a < (u32)EE_MAIN_MEM_SIZE && a != (u32)s7.offset;
}

u32 symbol_value(const char* name) {
  u32 sym = find_sym(name);
  return sym ? sym_value(sym) : 0;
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
  if (u32 sym = find_sym(name)) {
    return sym;
  }
  lg::debug("[goal2c] symbol {} doesn't exist: using the dummy", name);
  return kDummySymbol - L->sym_value_off;
}

u32 host_static(const char* obj, int seg, int off) {
  if (!g_cur_ofh || g_cur_obj != obj || seg < 0 || seg >= N_SEG) {
    lg::error("[goal2c] static asked for outside its object's link: {} seg {} +{}", obj, seg, off);
    return 0;
  }
  return g_cur_ofh->code_infos[seg].offset + (u32)off;
}

// With the native suspend, the KERNEL_DEBUG check of the suspend macro (gkernel-h.gc: "ERROR:
// suspend called without enough stack", when the stack used doesn't fit the 256-byte save area)
// doesn't apply: the stack is saved elsewhere, and C frames are bigger. C code skips that format.
u32 g_format_fn = 0;
bool g_suspend_native = false;
bool g_kernel_native = false;  // GOAL2C_NATIVE_KERNEL (see install_native_kernel)
constexpr char kSuspendStackMsg[] = "ERROR: suspend called without enough stack";

u64 host_call(u32 fn, int nargs, const u64* args) {
  if (fn == g_format_fn && g_suspend_native && nargs >= 2 && (u32)args[1]) {
    const char* str = Ptr<String>((u32)args[1])->data();
    if (strncmp(str, kSuspendStackMsg, sizeof(kSuspendStackMsg) - 1) == 0) {
      return 0;
    }
  }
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
constexpr u32 kLdrX16Lit8 = 0x58000050;  // ldr x16, #8 (64-bit literal 8 bytes ahead)

enum class Entry { ARGS, Q };

//! A GOAL function object that enters C function fn (see the file comment).
u32 make_c_entry(void* fn, Entry kind) {
  if (g_entry_next + kEntrySlot > kEntryZoneEnd) {
    lg::die("[goal2c] the C entry zone is full (0x{:x}..0x{:x})", kEntryZoneStart, kEntryZoneEnd);
  }
  u32 slot = g_entry_next;
  g_entry_next += kEntrySlot;
  memset(Ptr<u8>(slot).c(), 0, kEntrySlot);
  *Ptr<u32>(slot + 16).c() = function_type();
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

void host_jr(u32 fn, u64 sp, u64 ra, u64 a0, u64 a1, u64 a2, u64 a3);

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
  host.jr = host_jr;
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
  g_entry_orig.clear();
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
  static const char* keep_objs = std::getenv("GOAL2C_OBJ_GOAL");  // bisecting: obj,obj
  if (in_list(keep_objs, obj) || (keep_objs && strcmp(keep_objs, "all") == 0)) {
    lg::info("[goal2c] {}: kept in goalc code (GOAL2C_OBJ_GOAL)", obj);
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
  const u32 fn_type = function_type();
  // why functions stay in goalc's code (the check script reads these counts from the log)
  int replaced = 0, patched = 0, kept_pp = 0, kept_kernel = 0, kept_debug = 0, kept_env = 0,
      kept_short = 0;
  for (auto* e = info->funcs; e->name; e++) {
    std::string name = e->name;
    if (in_list(keep_goal, name)) {
      kept_env++;
      continue;
    }
    if ((e->flags & G2C_FN_WRITES_PP) && !g_suspend_native) {
      kept_pp++;  // suspend / with-proc: needs the native suspend
      continue;
    }
    if ((e->flags & G2C_FN_KERNEL_JUMP) && !g_kernel_native) {
      kept_kernel++;  // deactivate, enter-state...: their jumps need the native kernel
      continue;
    }
    if (e->seg == DEBUG_SEGMENT && ofh->code_infos[DEBUG_SEGMENT].size == 0) {
      kept_debug++;  // the debug segment isn't loaded (no -debug): the function doesn't exist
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
        u32 entry = make_c_entry(fn, kind);
        g_entry_orig[entry] = method_of(type, method_id);
        set_method(type, method_id, entry);
        installed = true;
      } else {
        lg::warn("[goal2c] {}: type {} isn't defined, {} isn't replaced", obj, type_name, name);
      }
    } else if (u32 fsym = find_sym(name.c_str())) {
      // (find, not intern: no symbols or strings are created in the heap)
      u32* value = &sym_value(fsym);
      // only if the top level left a function there
      if (*value != 0 && *Ptr<u32>(*value - 4).c() == fn_type) {
        u32 entry = make_c_entry(fn, kind);
        g_entry_orig[entry] = *value;
        *value = entry;
        installed = true;
      }
    }
    if (installed) {
      replaced++;
      continue;
    }
    // Without a symbol or method (lambdas: states, behaviors...): patch goalc's code in place
    // with  movz/movk x16, entry ; br x16  (20 bytes), or for a function of 16 to 19 bytes
    // ldr x16, #8 ; br x16 ; .quad entry  (16 bytes; the literal may be 4-byte aligned only,
    // which arm64 user space allows), or for a shorter one (Jak 2 has lambdas of 12 bytes)
    // b entry: the entry zone and the code are both in GOAL memory's executable view, less than
    // b's 128 MB apart. Whoever has the function's address (states, other functions, C code
    // through mov-fa) then enters the C.
    if (e->seg >= 0 && e->seg < N_SEG && e->length >= 4 && ofh->code_infos[e->seg].size != 0) {
      u32 entry = make_c_entry(fn, kind);
      u32 at = ofh->code_infos[e->seg].offset + (u32)e->offset;
      u8* code = Ptr<u8>(at).c();
      u64 target = (u64)(g_ee_main_mem_exec + entry);
      int off = 0;
      if (e->length >= 20) {
        off = emit_arm64_mov64(code, 16, target);
        put_u32(code, &off, kBrX16);
      } else if (e->length < 16) {
        s64 disp = (s64)entry - (s64)at;
        ASSERT(disp >= -(1LL << 27) && disp < (1LL << 27) && (disp & 3) == 0);
        put_u32(code, &off, 0x14000000u | ((u32)(disp >> 2) & 0x3ffffffu));  // b entry
      } else {
        put_u32(code, &off, kLdrX16Lit8);
        put_u32(code, &off, kBrX16);
        memcpy(code + off, &target, 8);
        off += 8;
      }
      flush_icache_goal(at, off);
      replaced++;
      patched++;
      continue;
    }
    lg::warn("[goal2c] {}: {} has no symbol or method and is too short to patch ({} bytes)", obj,
             name, e->length);
    kept_short++;
  }
  g_replaced[obj] = replaced;
  lg::info(
      "[goal2c] {}: {} functions translated ({} patched in place), {} stay in goalc code ({} write "
      "pp, {} kernel jump, {} debug segment not loaded, {} GOAL2C_FN_GOAL, {} too short to patch)",
      obj, replaced, patched, kept_pp + kept_kernel + kept_debug + kept_env + kept_short, kept_pp,
      kept_kernel, kept_debug, kept_env, kept_short);
}

/*!
 * Native suspend. GOAL's thread-suspend copies the process's used stack ([sp, stack-top), on
 * *dram-stack*) to the cpu-thread's 256-byte save area (PROCESS_STACK_SAVE_SIZE), and restores
 * only GOAL's callee-saved registers. C frames don't fit there, and C needs all of AAPCS64's
 * callee-saved registers back. So cpu-thread's thread-suspend and thread-resume (methods 10 and
 * 11) become g2c_native_suspend / g2c_native_resume: the same model (every process runs on the
 * same stack; suspending copies the used part out, resuming copies it back to the SAME address,
 * so pointers into the stack from C frames stay valid), but the copy goes to a host buffer
 * without a size limit, and the whole register context is saved on the stack before the copy.
 * - The thread's save area holds {magic, id, cookie}, which moves with the process if it's
 *   relocated. The cookie (unique per suspension) keeps a stale area from matching a live
 *   buffer that reused the id.
 * - As GOAL's suspend, a copy lasts until the thread's next suspension or the process's death:
 *   a thread can be resumed twice without suspending in between.
 * - A process that dies suspended is never resumed: deactivate (process method 10) goes
 *   through deactivate_hook, which frees its buffer.
 * Only with the goal2c library loaded (runs of goalc's code alone keep GOAL's).
 * GOAL2C_SUSPEND_GOAL=1 keeps GOAL's, and with it the functions that write pp stay in goalc's code.
 */
constexpr u32 kSuspendMagic = 0x53433247;  // "G2CS"
struct SuspendBuf {
  u32 cookie = 0;    // 0 = free
  u32 pid = 0;       // pid of the owner process (a relocated process keeps its pid)
  u32 restored = 0;  // times restored
  std::vector<u8> data;
  G2cCtx ctx;  // the native kernel's suspend: the thread's context
};
u64 g_susp_double_resume = 0;
std::vector<SuspendBuf> g_susp;
std::vector<u32> g_susp_free;
u32 g_susp_cookie = 0;
u32 g_susp_live = 0, g_susp_live_max = 0;
size_t g_susp_bytes_max = 0;
u64 g_susp_count = 0;
u32 g_sym_kernel_sp = 0, g_sym_suspended = 0, g_sym_running = 0;
u32 g_deactivate_orig = 0, g_deactivate_hook = 0;

template <typename T>
T& goal_field(u32 obj, u32 off) {
  return *(T*)(g_ee_main_mem + obj + off);
}

void susp_free(u32 id) {
  g_susp[id].cookie = 0;
  g_susp[id].data.clear();  // keeps the capacity
  g_susp_free.push_back(id);
  g_susp_live--;
}

//! pid of the thread's process
u32 thread_pid(u32 thread) {
  u32 proc = goal_field<u32>(thread, 4);
  return proc ? goal_field<u32>(proc, L->proc_pid) : 0;
}

//! The buffer of the thread's last suspension, if its area points to a live one of this process.
int susp_lookup(u32 thread) {
  u32 magic = goal_field<u32>(thread, 124), id = goal_field<u32>(thread, 128),
      cookie = goal_field<u32>(thread, 132);
  if (magic != kSuspendMagic || id >= g_susp.size() || g_susp[id].cookie == 0 ||
      g_susp[id].cookie != cookie || g_susp[id].pid != thread_pid(thread)) {
    return -1;
  }
  return (int)id;
}

u64 deactivate_hook(u64 proc) {
  u32 p = (u32)proc;
  u32 thread = p ? goal_field<u32>(p, L->proc_main_thread) : 0;
  if (thread) {
    int id = susp_lookup(thread);
    if (id >= 0) {
      susp_free((u32)id);
      goal_field<u32>(thread, 124) = 0;
    }
  }
  // deactivate of the current process doesn't return (it jumps to return-from-thread-dead)
  return host_call(g_deactivate_orig, 1, &proc);
}

//! After gkernel's functions are replaced: if process's deactivate became its C translation,
//! the hook calls that one.
void hook_deactivate() {
  if (!g_deactivate_hook) {
    return;
  }
  u32 process = symbol_value("process");
  u32 now = method_of(process, 10);
  if (now != g_deactivate_hook) {
    g_deactivate_orig = now;
    set_method(process, 10, g_deactivate_hook);
  }
}

//! A GOAL function object whose code is  movz/movk x16, target ; br x16  (into host asm).
u32 make_jmp_entry(void* target) {
  u32 slot = g_entry_next;
  g_entry_next += kEntrySlot;
  memset(Ptr<u8>(slot).c(), 0, kEntrySlot);
  *Ptr<u32>(slot + 16).c() = function_type();
  auto mem = Ptr<u8>(slot + 20);
  int off = emit_arm64_mov64(mem.c(), 16, (u64)target);
  put_u32(mem.c(), &off, kBrX16);
  flush_icache_goal(mem.offset, off);
  return mem.offset;
}

//! After gkernel links (cpu-thread, process and their methods exist).
void install_native_suspend() {
  g_susp.clear();
  g_susp_free.clear();
  g_susp_live = g_susp_live_max = 0;
  g_susp_bytes_max = 0;
  g_susp_count = 0;
  g_suspend_native = false;
  g_deactivate_hook = 0;
  g_format_fn = 0;
  if (std::getenv("GOAL2C_SUSPEND_GOAL")) {
    lg::info("[goal2c] suspend: GOAL's (GOAL2C_SUSPEND_GOAL)");
    return;
  }
  u32 cpu_thread = symbol_value("cpu-thread");
  u32 process = symbol_value("process");
  g_sym_kernel_sp = find_sym("*kernel-sp*");
  g_sym_suspended = find_sym("suspended");
  g_sym_running = find_sym("running");
  if (!cpu_thread || !process || !g_sym_kernel_sp || !g_sym_suspended || !g_sym_running) {
    lg::error("[goal2c] native suspend: kernel types or symbols are missing; keeping GOAL's");
    return;
  }
  auto replace_method = [](u32 type, int id, u32 entry) {
    g_entry_orig[entry] = method_of(type, id);
    set_method(type, id, entry);
  };
  replace_method(cpu_thread, 10, make_jmp_entry((void*)g2c_native_suspend));
  replace_method(cpu_thread, 11, make_jmp_entry((void*)g2c_native_resume));
  g_deactivate_orig = method_of(process, 10);
  g_deactivate_hook = make_c_entry((void*)deactivate_hook, Entry::ARGS);
  replace_method(process, 10, g_deactivate_hook);
  g_suspend_native = true;
  g_format_fn = symbol_value("format");
  lg::info("[goal2c] native suspend installed (stacks saved outside the heap)");
}

/*!
 * Native kernel (GOAL2C_NATIVE_KERNEL=1, with the library loaded): the kernel's 8 asm functions
 * written in C++ on three primitives (g2c_ctx_save, g2c_ctx_jump, g2c_run_on_stack), in the
 * design jak-vita chose for its ARM kernel (docs/notas/diseno_kernel_arm.md in
 * https://github.com/Diegoio68/jak-vita, ISC) and the Vita runtime follows with the same
 * primitives on ARMv7. Here they replace goalc's code in desktop mixed mode, so the suite checks
 * the design against goalc's kernel before it runs on a Vita.
 * - The kernel's context (kernel-dispatcher calling thread-resume or reset-and-call) is saved in
 *   g_kctx; return-from-thread(-dead) jumps back to it. *kernel-sp* isn't used.
 * - thread-suspend saves the thread's context in its SuspendBuf, copies [sp, stack-top) there
 *   (as the native suspend above) and jumps to the kernel; thread-resume copies the stack back
 *   to the same address and jumps into the context.
 * - A thread set up by set-to-run has pc = set-to-run-bootstrap: thread-resume calls rreg 0 with
 *   rreg 1..6 on the thread's stack, then return-from-thread-dead.
 * - A catch frame keeps {magic, id, cookie} in its rreg area (so the frame can move with its
 *   stack, which the suspend copies out and back), and its context in g_catch[id] (an arm64
 *   context doesn't fit the frame; ARMv7's does). throw-dispatch frees the frames it unwinds.
 * - pp: the GOAL -> C trampoline reloads pp from g_pp when a C function returns, also after a
 *   jump, so these set g_pp where GOAL's set pp.
 */
constexpr u32 kCatchMagic = 0x43433247;  // "G2CC"
struct CatchSlot {
  u32 cookie = 0;  // 0 = free
  G2cCtx ctx;
};
std::vector<CatchSlot> g_catch;
std::vector<u32> g_catch_free;
u32 g_catch_cookie = 0;
G2cCtx g_kctx;      // the kernel's context
G2cCtx g_jump_ctx;  // a context being jumped to (copied out of a slot that's freed first)
u64 g_kret = 0;     // what thread-resume / reset-and-call return to the kernel
u64 g_throw_value = 0;
u32 g_bootstrap_entry = 0, g_bootstrap_orig = 0;
// the thread, function and arguments to start on a stack (copied before the move)
u64 g_start_fn = 0, g_start_ret = 0;
u64 g_start_args[8];
int g_start_nargs = 0;
u32 g_fn_return_from_thread = 0, g_fn_return_from_thread_dead = 0;
// how often each part runs, logged now and then (evidence that the suite exercises them)
struct KernelCounts {
  u64 resume, start, reset_and_call, catches, throws, state_jumps, thread_jumps;
} g_kc;

// GOAL fields (offsets from the basic, as goal_field, the same in both games): thread process
// +4, pc +20, sp +24, stack-top +28, stack-size +32, rreg +36; stack-frame name +0, next +4;
// catch-frame rreg +60. The process's are in the Layout.
constexpr u32 kFrameNext = 4, kCatchArea = 60;

[[noreturn]] void to_kernel(u64 value) {
  g_kret = value;
  g2c_ctx_jump(&g_kctx, 1);
}

u64 k_return_from_thread(u64 value) {
  to_kernel(value);
}

u64 k_return_from_thread_dead(u64) {
  // GOAL: (deactivate pp), then back to the kernel. deactivate of the current process doesn't
  // return: it jumps to return-from-thread itself.
  u64 proc = g_pp & 0xffffffff;
  u64 r = 0;
  if (valid_goal((u32)proc)) {
    u32 type = *Ptr<u32>((u32)proc - 4).c();
    r = host_call(method_of(type, 10), 1, &proc);
  }
  to_kernel(r);
}

//! On a fresh stack: the function and arguments in g_start_*, then g_start_ret's function with
//! the result (return-from-thread or return-from-thread-dead, which jump to the kernel).
void start_on_stack(u64) {
  u64 args[8];
  memcpy(args, g_start_args, sizeof(args));
  u64 fn = g_start_fn, then = g_start_ret;
  int nargs = g_start_nargs;
  u64 r = host_call((u32)fn, nargs, args);
  if (then == g_fn_return_from_thread) {
    k_return_from_thread(r);
  }
  if (then == g_fn_return_from_thread_dead) {
    k_return_from_thread_dead(r);
  }
  host_call((u32)then, 1, &r);
  lg::die("[goal2c] native kernel: the return function 0x{:x} returned", (u32)then);
}

[[noreturn]] void start(u8* stack, u64 fn, const u64* args, int nargs, u32 then) {
  g_start_fn = fn;
  memset(g_start_args, 0, sizeof(g_start_args));
  memcpy(g_start_args, args, nargs * sizeof(u64));
  g_start_nargs = nargs;
  g_start_ret = then;
  g2c_run_on_stack(stack, start_on_stack, 0);
}

u64 k_reset_and_call(u64 thread64, u64 func) {
  g_kc.reset_and_call++;
  u32 thread = (u32)thread64;
  u32 proc = goal_field<u32>(thread, 4);
  g_pp = proc;
  goal_field<u32>(proc, L->proc_status) = g_sym_running;
  goal_field<u32>(proc, L->proc_top_thread) = thread;
  if (g2c_ctx_save(&g_kctx)) {
    return g_kret;
  }
  if (g_jak3) {
    const u32 top = goal_field<u32>(thread, 28);
    scrub_dead_stack(top, top);
  }
  // GOAL jumps to func with the argument registers as they are: (thread, func)
  const u64 args[2] = {thread64, func};
  start(g_ee_main_mem + goal_field<u32>(thread, 28), func, args, 2, g_fn_return_from_thread);
}

u32 alloc_susp(u32 thread) {
  if (int prev = susp_lookup(thread); prev >= 0) {
    susp_free((u32)prev);
  }
  u32 id;
  if (!g_susp_free.empty()) {
    id = g_susp_free.back();
    g_susp_free.pop_back();
  } else {
    id = (u32)g_susp.size();
    g_susp.emplace_back();
  }
  return id;
}

//! thread-suspend (method 10 of cpu-thread): the thread is in pp.
u64 k_thread_suspend(u64) {
  u32 thread = (u32)g_pp;
  u32 id = alloc_susp(thread);
  if (g2c_ctx_save(&g_susp[id].ctx)) {
    return 0;  // resumed: thread-resume copied the stack back and set pp to the process
  }
  auto& b = g_susp[id];
  u32 sp = (u32)(b.ctx.sp - (u64)g_ee_main_mem);
  u32 top = goal_field<u32>(thread, 28);
  if (top < sp || top - sp > 0x100000) {
    lg::die("[goal2c] native kernel: suspend of thread 0x{:x} with sp 0x{:x}, stack-top 0x{:x}",
            thread, sp, top);
  }
  if (++g_susp_cookie == 0) {
    g_susp_cookie = 1;
  }
  b.cookie = g_susp_cookie;
  b.pid = thread_pid(thread);
  b.restored = 0;
  b.data.assign(g_ee_main_mem + sp, g_ee_main_mem + top);
  goal_field<u32>(thread, 20) = 0;  // pc: not set-to-run-bootstrap
  goal_field<u32>(thread, 24) = sp;
  goal_field<u32>(thread, 124) = kSuspendMagic;
  goal_field<u32>(thread, 128) = id;
  goal_field<u32>(thread, 132) = b.cookie;
  g_susp_live++;
  g_susp_count++;
  g_susp_live_max = std::max(g_susp_live_max, g_susp_live);
  g_susp_bytes_max = std::max(g_susp_bytes_max, b.data.size());
  goal_field<u32>(goal_field<u32>(thread, 4), L->proc_status) = g_sym_suspended;
  g_pp = 0;
  to_kernel(0);
}

//! thread-resume (method 11 of cpu-thread), from the kernel.
u64 k_thread_resume(u64 thread64) {
  u32 thread = (u32)thread64;
  if (g2c_ctx_save(&g_kctx)) {
    return g_kret;
  }
  if ((++g_kc.resume & 0xffff) == 0) {
    lg::info(
        "[goal2c] native kernel: {} resumes, {} thread starts, {} reset-and-call, {} catches, {} "
        "throws, {} state jumps, {} jumps to return-from-thread",
        g_kc.resume, g_kc.start, g_kc.reset_and_call, g_kc.catches, g_kc.throws, g_kc.state_jumps,
        g_kc.thread_jumps);
  }
  u32 proc = goal_field<u32>(thread, 4);
  u32 pc = goal_field<u32>(thread, 20);
  // the stack copy and the scrub, as the native suspend's (it also sets top-thread and status)
  const bool start_fn = pc && (pc == g_bootstrap_entry || pc == g_bootstrap_orig);
  if (start_fn) {
    goal_field<u32>(thread, 24) = goal_field<u32>(thread, 28);  // as set-to-run left it
  }
  u64 restored = g2c_resume_restore(thread64, (u64)g_ee_main_mem + sym_value(g_sym_kernel_sp));
  g_pp = proc;
  if (start_fn) {
    // set-to-run-bootstrap: call rreg 0 with rreg 1..6, and deactivate when it returns
    g_kc.start++;
    u64 args[6];
    for (int i = 0; i < 6; i++) {
      args[i] = goal_field<u64>(thread, 36 + 8 * (i + 1));
    }
    start(g_ee_main_mem + goal_field<u32>(thread, 28), goal_field<u64>(thread, 36), args, 6,
          g_fn_return_from_thread_dead);
  }
  int id = susp_lookup(thread);
  if (!restored || id < 0) {
    lg::die(
        "[goal2c] native kernel: thread 0x{:x} of process 0x{:x} resumes without a saved "
        "context (pc 0x{:x})",
        thread, proc, pc);
  }
  g_jump_ctx = g_susp[id].ctx;
  g2c_ctx_jump(&g_jump_ctx, 1);
}

u64 k_set_to_run_bootstrap() {
  lg::die("[goal2c] native kernel: set-to-run-bootstrap called (only thread-resume starts it)");
  return 0;
}

int catch_lookup(u32 frame) {
  u32 magic = goal_field<u32>(frame, kCatchArea), id = goal_field<u32>(frame, kCatchArea + 4),
      cookie = goal_field<u32>(frame, kCatchArea + 8);
  if (magic != kCatchMagic || id >= g_catch.size() || !g_catch[id].cookie ||
      g_catch[id].cookie != cookie) {
    return -1;
  }
  return (int)id;
}

void catch_free(u32 id) {
  g_catch[id].cookie = 0;
  g_catch_free.push_back(id);
}

//! (method 0 catch-frame): links a catch frame at allocation and calls func with the 6
//! parameters; returns its result, or the value thrown to the frame.
u64 k_catch_frame_new(u64 allocation, u64 type, u64 name, u64 func, u64 param_block) {
  g_kc.catches++;
  u32 frame = (u32)allocation + 4;
  goal_field<u32>(frame - 4, 0) = (u32)type;
  goal_field<u32>(frame, 0) = (u32)name;
  u32 id;
  if (!g_catch_free.empty()) {
    id = g_catch_free.back();
    g_catch_free.pop_back();
  } else {
    id = (u32)g_catch.size();
    g_catch.emplace_back();
  }
  if (++g_catch_cookie == 0) {
    g_catch_cookie = 1;
  }
  g_catch[id].cookie = g_catch_cookie;
  goal_field<u32>(frame, kCatchArea) = kCatchMagic;
  goal_field<u32>(frame, kCatchArea + 4) = id;
  goal_field<u32>(frame, kCatchArea + 8) = g_catch_cookie;
  u32 pp = (u32)g_pp;
  goal_field<u32>(frame, kFrameNext) = goal_field<u32>(pp, L->proc_frame_top);
  goal_field<u32>(pp, L->proc_frame_top) = frame;
  if (g2c_ctx_save(&g_catch[id].ctx)) {
    return g_throw_value;  // thrown to: throw-dispatch unlinked and freed the frame
  }
  u64 args[6];
  memcpy(args, Ptr<u64>((u32)param_block).c(), sizeof(args));
  u64 ret = host_call((u32)func, 6, args);
  u32 cur = (u32)g_pp;
  goal_field<u32>(cur, L->proc_frame_top) =
      goal_field<u32>(goal_field<u32>(cur, L->proc_frame_top), kFrameNext);
  if (int at = catch_lookup(frame); at >= 0) {
    catch_free((u32)at);
  }
  goal_field<u32>(frame, kCatchArea) = 0;
  return ret;
}

u64 k_throw_dispatch(u64 frame64, u64 value) {
  g_kc.throws++;
  u32 frame = (u32)frame64;
  u32 pp = (u32)g_pp;
  int id = catch_lookup(frame);
  if (id < 0) {
    lg::die("[goal2c] native kernel: throw to 0x{:x}, which isn't a live catch frame", frame);
  }
  // the catch frames thrown past are gone too
  for (u32 f = goal_field<u32>(pp, L->proc_frame_top); valid_goal(f) && f != frame;
       f = goal_field<u32>(f, kFrameNext)) {
    if (int past = catch_lookup(f); past >= 0) {
      catch_free((u32)past);
      goal_field<u32>(f, kCatchArea) = 0;
    }
  }
  goal_field<u32>(pp, L->proc_frame_top) = goal_field<u32>(frame, kFrameNext);
  g_jump_ctx = g_catch[id].ctx;
  catch_free((u32)id);
  goal_field<u32>(frame, kCatchArea) = 0;
  g_throw_value = value;
  g2c_ctx_jump(&g_jump_ctx, 1);
}

//! g2c_rt_jr: the kernel's non-local jumps in translated code (see goal2c_rt.h). Without sp,
//! a jump to return-from-thread (deactivate of the running process, abandon-thread). With sp,
//! enter-state: fn runs on the stack that ends at sp, and when it returns, ra
//! (return-from-thread-dead).
void host_jr(u32 fn, u64 sp, u64 ra, u64 a0, u64 a1, u64 a2, u64 a3) {
  if (!g_kernel_native) {
    lg::die("[goal2c] a kernel jump (to 0x{:x}) without the native kernel", fn);
  }
  if (!sp) {
    g_kc.thread_jumps++;
    if (fn == g_fn_return_from_thread) {
      to_kernel(a0);
    }
    if (fn == g_fn_return_from_thread_dead) {
      k_return_from_thread_dead(a0);
    }
    lg::die("[goal2c] native kernel: a jump to 0x{:x}, which isn't return-from-thread", fn);
  }
  g_kc.state_jumps++;
  const u64 args[4] = {a0, a1, a2, a3};
  start((u8*)sp, fn, args, 4, (u32)ra);
}

//! After install_native_suspend (gkernel linked): the kernel's asm functions become the native
//! kernel's.
void install_native_kernel() {
  g_kernel_native = false;
  g_catch.clear();
  g_catch_free.clear();
  g_kc = {};
  const char* env = std::getenv("GOAL2C_NATIVE_KERNEL");
  if (!env || strcmp(env, "1") != 0 || !g_suspend_native) {
    return;
  }
  u32 cpu_thread = symbol_value("cpu-thread");
  u32 catch_frame = symbol_value("catch-frame");
  if (!cpu_thread || !catch_frame) {
    lg::error("[goal2c] native kernel: kernel types are missing; keeping goalc's");
    return;
  }
  auto replace_method = [](u32 type, int id, void* fn) {
    u32 entry = make_c_entry(fn, Entry::ARGS);
    g_entry_orig[entry] = method_of(type, id);
    set_method(type, id, entry);
  };
  auto replace_fn = [](const char* name, void* fn) -> u32 {
    u32 sym = find_sym(name);
    if (!sym) {
      lg::die("[goal2c] native kernel: {} isn't defined", name);
    }
    u32 entry = make_c_entry(fn, Entry::ARGS);
    g_entry_orig[entry] = sym_value(sym);
    sym_value(sym) = entry;
    return entry;
  };
  replace_method(cpu_thread, 10, (void*)k_thread_suspend);
  replace_method(cpu_thread, 11, (void*)k_thread_resume);
  replace_method(catch_frame, 0, (void*)k_catch_frame_new);
  g_fn_return_from_thread = replace_fn("return-from-thread", (void*)k_return_from_thread);
  g_fn_return_from_thread_dead =
      replace_fn("return-from-thread-dead", (void*)k_return_from_thread_dead);
  replace_fn("reset-and-call", (void*)k_reset_and_call);
  replace_fn("throw-dispatch", (void*)k_throw_dispatch);
  g_bootstrap_entry = replace_fn("set-to-run-bootstrap", (void*)k_set_to_run_bootstrap);
  g_bootstrap_orig = g_entry_orig[g_bootstrap_entry];
  g_kernel_native = true;
  lg::info("[goal2c] native kernel installed (thread switches, catch and throw in C++)");
}

#endif  // GOAL2C_MIXED_SUPPORTED

#if defined(__aarch64__) && !defined(__vita__)
// ---- C++ called from GOAL code, in Jak 3's deterministic runs ----
// C++ functions GOAL calls (the kernel's, through make_function_from_c, and mips2c's) run on the
// GOAL stack, and leave host pointers there (return addresses, heap pointers), which differ from
// run to run. Jak 3 code reads that stack before writing it, and ctysluma-start's traffic took
// different vehicles in two runs of the same code. In deterministic runs with GOAL2C_SCRUB_STACK
// these wrappers zero what the call left on the two shared stacks, below the GOAL code's sp.
constexpr int kDetSlots = 1024;
using CFn8 = u64 (*)(u64, u64, u64, u64, u64, u64, u64, u64);
using MipsFn = u64 (*)(void*);
CFn8 g_det_c_fns[kDetSlots];
MipsFn g_det_mips_fns[kDetSlots];
u32 g_det_mips_stack[kDetSlots];
int g_det_c_used = 0, g_det_mips_used = 0;

//! Zero the dead part of *dram-stack* or the fake scratchpad's stack below the caller's sp. Inline:
//! no call may put a frame in what it zeroes.
__attribute__((always_inline)) inline void zero_below_sp() {
  u64 sp;
  asm volatile("mov %0, sp" : "=r"(sp));
  const u64 base = (u64)g_ee_main_mem;
  if (sp <= base || sp >= base + (u64)EE_MAIN_MEM_SIZE) {
    return;
  }
  const u32 goal_sp = (u32)(sp - base);
  static u32 dram = 0, spad = 0;
  if (!dram) {
    dram = symbol_value("*dram-stack*");
    spad = symbol_value("*fake-scratchpad-stack*");
  }
  u32 lo = 0;
  if (dram && goal_sp > dram && goal_sp <= dram + L->dram_stack_size) {
    lo = dram + L->dram_stack_size - L->process_stack_size + 0x200;
  } else if (spad && goal_sp > spad && goal_sp <= spad + L->spad_stack_top) {
    lo = spad + L->spad_stack_lo;
  }
  for (volatile u64* q = (volatile u64*)(base + lo); lo && (u64)q + 8 <= sp; q++) {
    *q = 0;
  }
}

template <int N>
u64 det_c_fn(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6, u64 a7) {
  u64 r = g_det_c_fns[N](a0, a1, a2, a3, a4, a5, a6, a7);
  zero_below_sp();
  return r;
}
template <int N>
u64 det_mips_fn(void* ctx) {
  // its MIPS stack, below the context: mips2c code reads fields of its frame it didn't write
  // (sp-launch-particles-var's sprite fields a launcher doesn't set)
  const u32 size = (g_det_mips_stack[N] + 15) & ~15u;
  memset((u8*)ctx - size, 0, size);
  // and its ExecutionContext (1280 bytes on the GOAL stack, _mips2c_call_arm64): only the
  // arguments, s6, s7 and sp (the low 64 bits of 16-byte slots) are set, the rest is what the
  // stack held. sp-init-fields! xors the random generator with vf2.w before it writes vf2, so
  // random particle sizes came from dead stack (two runs that filled it with different bytes
  // differed from frame 2 in the particle sprites).
  u8* regs = (u8*)ctx;
  for (int r = 0; r < 32; r++) {
    const bool set = (r >= 4 && r <= 11) || r == 22 || r == 23 || r == 29;
    memset(regs + 16 * r + (set ? 8 : 0), 0, set ? 8 : 16);
  }
  memset(regs + 512, 0, 1280 - 512);  // fprs, vfs, acc, Q, I, hi, lo
  u64 r = g_det_mips_fns[N](ctx);
  zero_below_sp();
  return r;
}
template <int... N>
constexpr std::array<CFn8, sizeof...(N)> det_c_table(std::integer_sequence<int, N...>) {
  return {det_c_fn<N>...};
}
template <int... N>
constexpr std::array<MipsFn, sizeof...(N)> det_mips_table(std::integer_sequence<int, N...>) {
  return {det_mips_fn<N>...};
}
const auto g_det_c_table = det_c_table(std::make_integer_sequence<int, kDetSlots>{});
const auto g_det_mips_table = det_mips_table(std::make_integer_sequence<int, kDetSlots>{});

bool det_wrap_on() {
  static const bool scrub = std::getenv("GOAL2C_SCRUB_STACK") != nullptr;
  return scrub && deterministic_mode() && g_game_version == GameVersion::Jak3;
}
#endif

}  // namespace

void* deterministic_c_fn(void* fn) {
#if defined(__aarch64__) && !defined(__vita__)
  if (det_wrap_on() && g_det_c_used < kDetSlots) {
    g_det_c_fns[g_det_c_used] = (CFn8)fn;
    return (void*)g_det_c_table[g_det_c_used++];
  }
#endif
  return fn;
}

u64 (*deterministic_mips2c(u64 (*exec)(void*), u32 stack_size))(void*) {
#if defined(__aarch64__) && !defined(__vita__)
  if (det_wrap_on() && g_det_mips_used < kDetSlots) {
    g_det_mips_fns[g_det_mips_used] = exec;
    g_det_mips_stack[g_det_mips_used] = stack_size;
    return g_det_mips_table[g_det_mips_used++];
  }
#endif
  return exec;
}

//! GOAL2C_FLUSH_DENORMALS=1 (deterministic mode): the EE thread's float math flushes denormals to
//! zero (arm64's FPCR.FZ, ARMv7's FPSCR.FZ), as ARMv7's NEON always does and as Vita3K does for
//! all float math. A desktop run then computes what the Vita does (vita/scripts/vita-replay.py).
void flush_denormals_if_asked() {
  static const bool on = std::getenv("GOAL2C_FLUSH_DENORMALS") != nullptr && deterministic_mode();
  if (!on) {
    return;
  }
#if defined(__aarch64__)
  u64 fpcr;
  asm volatile("mrs %0, fpcr" : "=r"(fpcr));
  if (!(fpcr & (1ULL << 24))) {
    asm volatile("msr fpcr, %0" : : "r"(fpcr | (1ULL << 24)));
  }
#elif defined(__arm__)
  u32 fpscr;
  asm volatile("vmrs %0, fpscr" : "=r"(fpscr));
  if (!(fpscr & (1U << 24))) {
    asm volatile("vmsr fpscr, %0" : : "r"(fpscr | (1U << 24)));
  }
#endif
}

void after_link_jak1(const char* object_name, ObjectFileHeader* ofh) {
  flush_denormals_if_asked();
  std::string obj = object_name;
  auto slash = obj.find_last_of("/\\");
  if (slash != std::string::npos) {
    obj = obj.substr(slash + 1);
  }
  if (obj == "gcommon") {
    // the kernel's first object: a new runtime starts (the tests start several)
    set_game();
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
    if (obj == "gkernel") {
      install_native_suspend();
      install_native_kernel();
    }
    replace_functions(obj, ofh);
    if (obj == "gkernel") {
      hook_deactivate();
    }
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

//! In a pc-port merc packet (bones.gc, pc-merc-draw-request), zeroes what the renderer doesn't
//! read and the game leaves uninitialized:
//! - the DMA buffer's old contents where the packet only fills part of its qwords: after the
//!   name's NUL, the water flag's upper 8 bytes, the upper 12 bytes of each matrix pointer, the
//!   14 bytes after pc-merc-flags' 18, and after the fades and the merc-effect pointers.
//! The 40 blend shape weights stay in the hash: draw-bones (bones.gc) zeroes them before filling
//! the model's own, as jak-vita does.
//! Layout: name 128, lights 112, water 16 (Jak 1), matrix slot string 128 and a 16-byte pointer
//! per slot, flags 32 (effect count at +16, bit flags at +17; 4 = pc-blerc), with pc-blerc 40
//! weights, then the fades and a pointer to each merc-effect. The packet is recognized by the
//! first effect pointer, which must point into a merc-ctrl (checked by its type). Returns false
//! (nothing changed) for any other packet.
bool mask_merc_packet(u8* data, u32 size, u32 merc_ctrl_type) {
  // Jak 2's packet (foreground.gc) has no water qword
  const u32 kSlots = 128 + 112 + (g_jak2 ? 0 : 16);
  constexpr u32 kMaxBlerc = 40, kMaxEffect = 64;
  if (!merc_ctrl_type || size < kSlots + 128 + 32) {
    return false;
  }
  u32 n = 0;
  while (n < 128 && data[kSlots + n] != 0xff) {
    if (data[kSlots + n] >= 128) {
      return false;
    }
    n++;
  }
  for (u32 i = n; i < 128; i++) {
    if (data[kSlots + i] != 0xff) {
      return false;
    }
  }
  u32 flags = kSlots + 128 + 16 * n;
  if (flags + 32 > size) {
    return false;
  }
  u32 effects = data[flags + 16], bits = data[flags + 17];
  if (effects == 0 || effects >= kMaxEffect) {
    return false;
  }
  const bool blerc = bits & 4;
  u32 weights = flags + 32;
  u32 ptrs = weights + (blerc ? kMaxBlerc * 4 : 0) + ((effects * 4 + 15) / 16) * 16;
  if (ptrs + 4 > size) {
    return false;
  }
  // merc-ctrl: effects inline at +112 of its memory (object + 108), +160 in Jak 2, +176 in Jak 3
  u32 effect0;
  memcpy(&effect0, data + ptrs, 4);
  u32 ctrl = effect0 - (g_jak3 ? 172 : g_jak2 ? 156 : 108);
  if (effect0 < 0x1000 || effect0 >= (u32)EE_MAIN_MEM_SIZE ||
      *Ptr<u32>(ctrl - 4).c() != merc_ctrl_type) {
    return false;
  }
  // name: after its NUL
  u8* nul = (u8*)memchr(data, 0, 128);
  if (nul) {
    memset(nul, 0, data + 128 - nul);
  }
  if (!g_jak2) {
    memset(data + 128 + 112 + 8, 0, 8);  // water: a u64 in a qword
  }
  for (u32 i = 0; i < n; i++) {
    memset(data + kSlots + 128 + 16 * i + 4, 0, 12);  // matrix pointers: 4 bytes each in a qword
  }
  memset(data + flags + 18, 0, 14);
  // fades and merc-effect pointers: 4 bytes per effect, in whole qwords
  u32 fades = ptrs - ((effects * 4 + 15) / 16) * 16;
  for (u32 at : {fades, ptrs}) {
    u32 used = effects * 4, total = ((effects * 4 + 15) / 16) * 16;
    if (at + total <= size) {
      memset(data + at + used, 0, total - used);
    }
  }
  return true;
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
  u32 root = *Ptr<u32>(proc + L->pd_root).c();  // process-drawable root (trsqv)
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

#if defined(GOAL2C_MIXED_SUPPORTED) || defined(__vita__)
u64 call_goal_fn(u32 fn, u64 a, u64 b, u64 c = 0) {
#ifdef __vita__
  return vita_kernel::call_goal(fn, a, b, c, g2c_pp);
#else
  u64 args[3] = {a, b, c};
  return host_call(fn, 3, args);
#endif
}

//! Runs in the listener's process, as a REPL form would: (start 'play <continue point>).
//! Entered through a C entry, so pp is the listener's process, as for a REPL form.
u64 jump_fn() {
  const char* name = g_jump_name.c_str();
  u32 gi = symbol_value("*game-info*");
  u32 start = symbol_value("start");
  u32 play = find_sym("play");
  if (!*name || !gi || !start || !play) {
    lg::error("[jump] *game-info*, start or 'play is missing");
    return s7.offset;
  }
  u32 gi_type = *Ptr<u32>(gi - 4).c();
  if (g_jak3 && !g_progress_tasks.empty()) {
    // Jak 3's progress: (play-task <task> 'debug 'play) for each task, as the debug menu's play
    // and the speedrun mode's starts do: the game's state reset, and the task's nodes up to its
    // play node closed (game-task-node). The continue point is still GOAL2C_JUMP's (each task's
    // own play continue point is in game-task.gc).
    u32 play_task = symbol_value("play-task");
    u32 debug = find_sym("debug");
    for (int task : g_progress_tasks) {
      u64 cont = play_task && debug ? call_goal_fn(play_task, (u64)task, debug, play) : 0;
      // a string (its play continue point) or #f
      lg::info("[jump] progress: (play-task {} 'debug 'play) -> {}", task,
               valid_goal((u32)cont) ? (const char*)Ptr<u8>((u32)cont + 4).c() : "#f");
    }
  }
  u32 get_cont = method_of(gi_type, g_jak3 ? 19 : g_jak2 ? 20 : 18);  // get-continue-by-name
  u64 cont = call_goal_fn(get_cont, gi, g_jump_string);
  if ((u32)cont == (u32)s7.offset || (u32)cont == 0) {
    lg::error("[jump] unknown continue point {}", name);
    return s7.offset;
  }
  if (g_jak2) {
    // Jak 2's title plays its intro scene (title-disk-intro) until a button is pressed. A start
    // under it kills the title level, and the scene's cleanup then calls that level's freed code
    // (a jump into zeroed memory, on the desktop with a window too). Stopped first, while the
    // level is still there, as vita-suite.py does on the command channel.
    u32 kill = symbol_value("kill-by-type");
    u32 scene_player = symbol_value("scene-player");
    u32 pool = symbol_value("*active-pool*");
    if (kill && scene_player && pool) {
      call_goal_fn(kill, scene_player, pool);
    }
  }
  lg::info("[jump] frame {}: (start 'play {})", g_fingerprint_frame, name);
  u64 ret = call_goal_fn(start, play, cont);
  if (g_jak2) {
    if ((!g_jak3 && !g_progress_tasks.empty()) || g_progress_cells >= 0) {
      lg::warn("[jump] GOAL2C_PROGRESS is for Jak 1 and 3, GOAL2C_CELLS for Jak 1");
    }
    return ret;
  }
  // progress the level's mechanics need (flut flut, zoomer...): close each stage of the task.
  // Only stages the task has: for another status, close-specific-task! prints an error with
  // task-status->string, a defun-debug, which isn't defined without -debug (format then gets the
  // status itself as a string and the runtime asserts).
  u32 close_task = symbol_value("close-specific-task!");
  u32 get_control = symbol_value("get-task-control");
  for (int task : g_progress_tasks) {
    u32 control = (u32)call_goal_fn(get_control, (u64)task, 0);
    u32 stages = valid_goal(control) ? *Ptr<u32>(control + 4).c() : 0;  // (array task-cstage)
    s32 n = valid_goal(stages) ? *Ptr<s32>(stages).c() : 0;
    for (s32 i = 0; i < n && i < 64; i++) {
      u32 stage = *Ptr<u32>(stages + 12 + 4 * (u32)i).c();  // array data: references
      if (valid_goal(stage) && *Ptr<u64>(stage).c() == (u64)task) {
        call_goal_fn(close_task, (u64)task, *Ptr<u64>(stage + 8).c());  // game-task, status
      }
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
  flush_denormals_if_asked();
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
  *Ptr<u32>(slot + 16).c() = string_type();
  *Ptr<u32>(slot + 20).c() = (u32)len;
  memcpy(Ptr<u8>(slot + 24).c(), name, len);
  g_jump_string = slot + 20;
  // as a REPL message: the kernel runs it in the listener's process
  listener_function() = make_c_entry((void*)jump_fn, Entry::ARGS);
#elif defined(__vita__)
  // The same in the all-native runtime: the name in the entry zone, and a function object there
  // whose native code (its first word) is jump_fn, run by the kernel as a REPL message.
  size_t len = std::min<size_t>(strlen(name), 0xf0);
  u32 slot = g_entry_next;
  g_entry_next += 2 * kEntrySlot + 0x100;
  memset(Ptr<u8>(slot).c(), 0, 2 * kEntrySlot + 0x100);
  *Ptr<u32>(slot + 16).c() = string_type();
  *Ptr<u32>(slot + 20).c() = (u32)len;
  memcpy(Ptr<u8>(slot + 24).c(), name, len);
  g_jump_string = slot + 20;
  u32 fn_slot = slot + kEntrySlot + 0x100;
  *Ptr<u32>(fn_slot + 16).c() = function_type();
  vita_kernel::set_native(fn_slot + 20, (void*)&jump_fn);
  listener_function() = fn_slot + 20;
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

//! Where a dump goes: GOAL2C_DUMP_PREFIX<what>_<frame>.bin, or <what>_<frame>_<c|goalc>.bin.
std::string dump_path(const char* what, u64 frame) {
  static const char* prefix = std::getenv("GOAL2C_DUMP_PREFIX");
  if (prefix && *prefix) {
    return fmt::format("{}{}_{}.bin", prefix, what, frame);
  }
  static const char* lib = std::getenv("GOAL2C_LIB");
  return fmt::format("{}_{}_{}.bin", what, frame, lib && *lib ? "c" : "goalc");
}

/*!
 * Game-state fingerprint (GOAL2C_STATE=1, with GOAL2C_FINGERPRINT): a hash of what the game
 * computes, whether or not it's drawn (the DMA hash only sees what reaches the renderer). Hashed
 * at the same point as the DMA chain, when no process runs:
 * - every node of the process tree under *active-pool*, in tree order: type, name, and for a
 *   process its pid, status, mask, state, next-state, entity and how much of its heap it has
 *   used; for a process-drawable also its root (trans, quat, scale and, for a trsqv, the
 *   velocities and dir-targ), state-time and its joint-control's active channels (command,
 *   frame-group, frame-num, frame-interp, num-func, params): where everything is and how it's
 *   animated, the player included; for the camera's processes (camera-master, camera-slave,
 *   camera-combiner), all their own fields;
 * - *game-info* (life, money, cells, deaths, times...) with its perm lists (entity and task
 *   progress), and *math-camera* (the camera matrices and fov).
 * Chosen fields, not whole heaps: the game leaves uninitialized bytes in its heaps (an event's
 * unset params stored in a field, joint channels past the active ones, a dead thread's stack save
 * area), and those differ between C and goalc frames without changing the game.
 * A word that holds a C entry object hashes as the goalc function it replaced (function values
 * like num-func and trans-hook).
 * GOAL2C_STATE_DETAIL=<frame>[,<frame>...] logs a hash per node and global at those frames and
 * writes the words hashed to state_<frame>_<c|goalc>.bin (a 16-byte header per node: node,
 * address, size; GOAL2C_DUMP_PREFIX changes the name), to find what differs.
 */
struct StateHasher {
  u64 h = 0xcbf29ce484222325ULL;
  u64 bytes = 0;
  FILE* dump = nullptr;
  std::vector<u32> node;  // this node's words
  static u32 unmap(u32 w) {
    if (w >= kEntryZoneStart && w < g_entry_next) {
      auto it = g_entry_orig.find(w);
      if (it != g_entry_orig.end()) {
        return it->second;
      }
    }
    return w;
  }
  void word(u32 w) { node.push_back(unmap(w)); }
  void words(u32 addr, u32 n) {
    for (u32 i = 0; i < n; i++) {
      word(*Ptr<u32>(addr + 4 * i).c());
    }
  }
  //! Floats (positions, rotations, velocities): never a function, so not unmapped. A float's bits
  //! can equal a C entry's address (gungame-start: a barge's quaternion x, 5.4e-36, read as
  //! #x4e4ecd4 and hashed as the goalc function it replaced).
  void floats(u32 addr, u32 n) {
    for (u32 i = 0; i < n; i++) {
      node.push_back(*Ptr<u32>(addr + 4 * i).c());
    }
  }
  //! Ends a node: mixes its words into the hash, returns the node's own hash.
  u64 end(u32 tag, u32 addr) {
    u64 own = 0xcbf29ce484222325ULL;
    for (u32 w : node) {
      own = (own ^ w) * 0x100000001b3ULL;
      h = (h ^ w) * 0x100000001b3ULL;
      h ^= h >> 29;
    }
    bytes += 4 * node.size();
    if (dump) {
      u32 hdr[4] = {tag, addr, (u32)(4 * node.size()), 0};
      fwrite(hdr, 4, 4, dump);
      fwrite(node.data(), 4, node.size(), dump);
    }
    node.clear();
    return own;
  }
};

bool valid_obj(u32 a) {
  return a >= 0x1000 && a < (u32)EE_MAIN_MEM_SIZE && a != (u32)s7.offset;
}

bool type_is(u32 type, u32 ancestor) {
  for (int i = 0; i < 64 && valid_obj(type); i++) {
    if (type == ancestor) {
      return true;
    }
    u32 parent = type_parent(type);
    if (parent == type) {
      break;
    }
    type = parent;
  }
  return false;
}

std::string goal_name(u32 obj, u32 string_type) {
  if (valid_obj(obj) && *Ptr<u32>(obj - 4).c() == string_type) {
    return Ptr<String>(obj)->data();
  }
  if (obj >= SymbolTable2.offset && obj < LastSymbol.offset) {
    if (const char* str = symbol_name(obj)) {  // a symbol
      return str;
    }
  }
  return fmt::format("@{:x}", obj);
}

// process types whose own fields are all hashed (no uninitialized fields seen in them)
constexpr char kStateWholeTypes[] = "camera-master,camera-slave,camera-combiner";

void state_fingerprint() {
  static const bool enabled = std::getenv("GOAL2C_STATE") != nullptr;
  if (!enabled) {
    return;
  }
  static const char* detail_env = std::getenv("GOAL2C_STATE_DETAIL");  // frame[,frame...]
  const bool detail = detail_env && in_list(detail_env, std::to_string(g_fingerprint_frame));
  StateHasher st;
  if (detail) {
    auto path = dump_path("state", g_fingerprint_frame);
    st.dump = fopen(path.c_str(), "wb");
    lg::info("[state] dump in {}", path);
  }
  const u32 process_type = symbol_value("process");
  const u32 drawable_type = symbol_value("process-drawable");
  const u32 trsqv_type = symbol_value("trsqv");
  const u32 joint_control_type = symbol_value("joint-control");
  const u32 str_type = string_type();
  const u32 root = symbol_value("*active-pool*");
  u32 nodes = 0, procs = 0;
  // depth first over child / brother (both (pointer process-tree): a ppointer)
  std::vector<u32> todo;
  if (valid_obj(root)) {
    todo.push_back(root);
  }
  while (!todo.empty() && nodes < 100000) {
    u32 p = todo.back();
    todo.pop_back();
    nodes++;
    u32 type = *Ptr<u32>(p - 4).c();
    for (u32 link : {*Ptr<u32>(p + L->tree_brother).c(), *Ptr<u32>(p + L->tree_child).c()}) {
      if (valid_obj(link) && valid_obj(*Ptr<u32>(link).c())) {
        todo.push_back(*Ptr<u32>(link).c());
      }
    }
    // process-tree: name +0, mask +4
    st.word(type);
    st.word(*Ptr<u32>(p).c());
    st.word(*Ptr<u32>(p + 4).c());
    const bool is_proc = process_type && type_is(type, process_type);
    if (is_proc) {
      procs++;
      for (u32 off :
           {L->proc_status, L->proc_pid, L->proc_entity, L->proc_state, L->proc_next_state}) {
        st.word(*Ptr<u32>(p + off).c());
      }
      st.word(*Ptr<u32>(p + L->proc_heap_cur).c() - *Ptr<u32>(p + L->proc_heap_base).c());
    }
    if (is_proc && drawable_type && type_is(type, drawable_type)) {
      st.words(p + L->pd_state_time, 2);
      u32 r = *Ptr<u32>(p + L->pd_root).c();
      if (valid_obj(r)) {
        // trs: trans, quat, scale at +12; trsqv: transv, rotv, scalev, dir-targ at +60
        u32 rtype = *Ptr<u32>(r - 4).c();
        st.floats(r + 12, 12);
        if (trsqv_type && type_is(rtype, trsqv_type)) {
          st.floats(r + 60, 16);
        }
      }
      u32 skel = *Ptr<u32>(p + L->pd_skel).c();
      if (joint_control_type && valid_obj(skel) && *Ptr<u32>(skel - 4).c() == joint_control_type) {
        if (g_jak2) {
          // active-channels (uint8) at +3; 64-byte channels at +60: frame-group .. frame-interp
          // (9 words from +4) and command (int64 at +48)
          s32 active = *Ptr<u8>(skel + 3).c();
          st.word((u32)active);
          for (s32 c = 0; c < active; c++) {
            st.words(skel + 60 + 64 * (u32)c + 4, 9);
            st.words(skel + 60 + 64 * (u32)c + 48, 2);
          }
        } else {
          s32 active = std::clamp(*Ptr<s32>(skel + 20).c(), 0, 64);
          st.word((u32)active);
          for (s32 c = 0; c < active; c++) {
            st.words(skel + 44 + 48 * (u32)c + 4, 7);  // command .. param 1
          }
        }
      }
    }
    if (is_proc && in_list(kStateWholeTypes, goal_name(type_symbol(type), str_type))) {
      // the camera's processes: all their own fields (trans, velocities, matrices, settings)
      u32 size = type_size(type);
      if (size > L->proc_end + 4 && size < 0x10000) {
        st.words(p + L->proc_end, (size - L->proc_end - 4) / 4);
      }
    }
    u64 own = st.end(nodes, p);
    if (detail) {
      u32 state = is_proc ? *Ptr<u32>(p + L->proc_state).c() : 0;  // a state's name is at +0
      lg::info("[state-node] {} {} {} {} pid {} {:016x} {}", g_fingerprint_frame, nodes,
               goal_name(type_symbol(type), str_type), goal_name(*Ptr<u32>(p).c(), str_type),
               is_proc ? *Ptr<s32>(p + L->proc_pid).c() : -1, own,
               valid_obj(state) ? goal_name(*Ptr<u32>(state).c(), str_type) : "-");
    }
  }
  auto global = [&](const char* what, u32 obj, u32 size, u32 tag) {
    if (!valid_obj(obj) || obj - 4 + size > (u32)EE_MAIN_MEM_SIZE) {
      return;
    }
    st.words(obj - 4, size / 4);
    u64 own = st.end(tag, obj);
    if (detail) {
      lg::info("[state-global] {} {} {:016x}", g_fingerprint_frame, what, own);
    }
  };
  auto basic_size = [](u32 obj) { return valid_obj(obj) ? type_size(*Ptr<u32>(obj - 4).c()) : 0; };
  // an inline-array-class: length at +0, and the type's heap-base is the element size
  auto inline_array_size = [](u32 obj) {
    if (!valid_obj(obj)) {
      return 0u;
    }
    u32 t = *Ptr<u32>(obj - 4).c();
    return type_size(t) + std::min<u32>(*Ptr<u32>(obj).c(), 0x10000) * type_heap_base(t);
  };
  u32 gi = symbol_value("*game-info*");
  global("*game-info*", gi, basic_size(gi), 0xfff00001);
  if (valid_obj(gi)) {
    // perm-list, task-perm-list: Jak 1 +96 and +100, Jak 2 +228 and +232, Jak 3 +384 and +388
    const u32 at = g_jak3 ? 384 : g_jak2 ? 228 : 96;
    u32 perm = *Ptr<u32>(gi + at).c(), task_perm = *Ptr<u32>(gi + at + 4).c();
    global("perm-list", perm, inline_array_size(perm), 0xfff00002);
    global("task-perm-list", task_perm, inline_array_size(task_perm), 0xfff00003);
  }
  u32 mc = symbol_value("*math-camera*");
  global("*math-camera*", mc, basic_size(mc), 0xfff00004);
  if (st.dump) {
    fclose(st.dump);
  }
  lg::info("[state] {} {:016x} ({} nodes, {} processes, {} bytes)", g_fingerprint_frame, st.h,
           nodes, procs, st.bytes);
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
  // GOAL2C_MEM_DUMP=<frame>:<start>:<size> (hex addresses): write that part of GOAL memory at
  // that frame to mem_<frame>.bin (GOAL2C_DUMP_PREFIX changes the name), to find where two
  // machines' heaps start to differ
  static const char* mem_env = std::getenv("GOAL2C_MEM_DUMP");
  if (mem_env) {
    unsigned long long frame = 0;
    unsigned start = 0, size = 0;
    if (sscanf(mem_env, "%llu:%x:%x", &frame, &start, &size) == 3 && frame == g_fingerprint_frame &&
        (u64)start + size <= EE_MAIN_MEM_SIZE) {
      auto path = dump_path("mem", g_fingerprint_frame);
      if (FILE* f = fopen(path.c_str(), "wb")) {
        fwrite(g_ee_main_mem + start, 1, size, f);
        fclose(f);
        lg::info("[fingerprint] memory {:x}+{:x} in {}", start, size, path);
      }
      // GOAL2C_MEM_DUMP_SYMS=<name>,...: those symbols' values, to tell what's where in the dump
      if (const char* syms = std::getenv("GOAL2C_MEM_DUMP_SYMS")) {
        std::string list = syms;
        size_t at = 0;
        while (at <= list.size()) {
          size_t end = list.find(',', at);
          end = end == std::string::npos ? list.size() : end;
          std::string name = list.substr(at, end - at);
          if (!name.empty()) {
            lg::info("[fingerprint] symbol {} = {:x}", name, symbol_value(name.c_str()));
          }
          at = end + 1;
        }
      }
    }
  }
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
    auto path = dump_path("fingerprint", g_fingerprint_frame);
    dump = fopen(path.c_str(), "wb");
    lg::info("[fingerprint] dump in {}", path);
  }
  // The processes' stack (*dram-stack*, 32 KB in the global heap, 64 KB in Jak 3). Some structures
  // are made with (new 'stack ...) and the DMA chain points to them there: when the chain is sent,
  // the rest of that area holds what later calls left (return addresses, C or goalc frames,
  // temporaries). Those bytes are masked; the strict hash includes them. The same for the desktop's
  // fake scratchpad stack (*fake-scratchpad-stack*: 64 KB, stack top at +32 KB, 128 KB and +128 KB
  // in Jak 3; the low part is work data and IS compared). No process runs when the chain is sent:
  // both stacks are dead.
  struct Range {
    u32 lo, hi;
  };
  Range stacks[2] = {{0, 0}, {0, 0}};
  if (u32 arr = symbol_value("*dram-stack*")) {
    stacks[0] = {arr - 16, arr + L->dram_stack_size + 16};
  }
  if (u32 base = symbol_value("*fake-scratchpad-stack*")) {
    stacks[1] = {base + L->spad_stack_lo, base + L->spad_stack_top + 16};
  }
  u64 stack_masked = 0;
  const u32 merc_ctrl_type = symbol_value("merc-ctrl");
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
    } else if (vif1_cmd == 0x08 && t.size_bytes &&
               (masked.assign(t.data, t.data + t.size_bytes),
                mask_merc_packet(masked.data(), t.size_bytes, merc_ctrl_type))) {
      // pc-port merc packet: padding the game doesn't set
      mix_one(h, masked.data(), t.size_bytes);
    } else if (g_jak2 && t.size_bytes &&
               ((vif1_cmd == 0x08 && t.size_bytes == 400) ||
                (vif1_cmd == 0 && ((t.transferred_tag >> 24) & 0x7f) == 0x08))) {
      // Jak 2's pc-port camera packet (background.gc, add-pc-camera-data, 25 qwords) leaves
      // qwords 4-7 and 23-24 as the buffer held them, and texture-anim's pc-port packets (vif0
      // pc-port) carry (S, T, Q=1.0, w) vectors: the same garbage w as in UNPACK data. The
      // camera packet's fog (qword 13) sets x, y and z only, and the renderers read only those.
      masked.assign(t.data, t.data + t.size_bytes);
      mask_unpack_stq_w(masked.data(), t.size_bytes);
      if (vif1_cmd == 0x08 && t.size_bytes == 400) {
        memset(masked.data() + 13 * 16 + 12, 0, 4);
      }
      mix_one(h, masked.data(), t.size_bytes);
    } else if ((vif1_cmd & 0x6f) == 0x6c && t.size_bytes) {
      // UNPACK V4-32 to VU1: the same garbage in the w of (S, T, Q=1.0, w) vectors
      masked.assign(t.data, t.data + t.size_bytes);
      mask_unpack_stq_w(masked.data(), t.size_bytes);
      u32 vif1 = (u32)(t.transferred_tag >> 32);
      if ((vif1 & 0xffff) == 0x370 && ((vif1 >> 16) & 0xff) == 13 && t.size_bytes == 13 * 16) {
        // shadow-vu1-constants (shadow-vu1-add-constants): only fog's x is set; y, z, w keep
        // what the DMA buffer held before, often part of a merc packet this frame built and
        // dropped
        memset(masked.data() + 5 * 16 + 4, 0, 12);
      }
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
  state_fingerprint();
  lg::info("[fingerprint] {} {:016x} strict {:016x} ({} transfers, {} bytes, {} on stacks)",
           g_fingerprint_frame++, h, hs, transfers, bytes, stack_masked);
}

void after_dma_chain(u32 chain) {
  static const bool enabled = std::getenv("GOAL2C_FINGERPRINT") != nullptr;
  if (!enabled) {
    return;
  }
  // The frame's DMA buffers (display-frame calc-buf, debug-buf, global-buf) are zeroed once the
  // chain is sent. A packet that fills only part of its qwords (a vector with only x set, a
  // 4-byte pointer in a qword) leaves there what the buffer held two frames before, which can be
  // anything the code left uninitialized then. Zeroed buffers make those bytes the same in every
  // run. Only in deterministic runs: the game's own code never reads a sent frame's buffers.
  const u32 disp = symbol_value("*display*");
  const u32 frame_type = symbol_value("display-frame");
  const u32 buffer_type = symbol_value("dma-buffer");
  if (!disp || disp == (u32)s7.offset || !frame_type || !buffer_type) {
    return;
  }
  // *display* frames. Jak 1: virtual-frame 6 :inline at +568, 20 bytes each (allow-misaligned),
  // frame at +16. Jak 2: display-frame 2 at +12. A frame's buffers and its buckets (where the
  // chain starts) are allocated together.
  for (u32 i = 0; i < (g_jak2 ? 2u : 6u); i++) {
    u32 frame =
        g_jak2 ? *Ptr<u32>(disp - 4 + 12 + 4 * i).c() : *Ptr<u32>(disp - 4 + 568 + 20 * i + 16).c();
    if (!frame || frame >= (u32)EE_MAIN_MEM_SIZE || *Ptr<u32>(frame - 4).c() != frame_type) {
      continue;
    }
    u32 bufs[3], lo = ~0u, hi = 0;
    int n = 0;
    for (u32 off : {8u, 36u, 40u}) {  // calc-buf, debug-buf, global-buf
      u32 buf = *Ptr<u32>(frame - 4 + off).c();
      if (buf && buf < (u32)EE_MAIN_MEM_SIZE && *Ptr<u32>(buf - 4).c() == buffer_type &&
          buf - 4 + 16 + *Ptr<u32>(buf).c() <= (u32)EE_MAIN_MEM_SIZE &&
          std::find(bufs, bufs + n, buf) == bufs + n) {
        bufs[n++] = buf;
        lo = std::min(lo, buf - 4);
        hi = std::max(hi, buf - 4 + 16 + *Ptr<u32>(buf).c());
      }
    }
    if (chain < lo || chain >= hi) {
      continue;
    }
    // Only as far as any frame filled the buffer (the most its base pointer reached): the game
    // keeps other things past that. Jak 2's bigmap loads the world map and the progress-minimap
    // texture page into the end of frame 0's global-buf, and zeroing all of it erased the file
    // before it was linked (title-start).
    static std::unordered_map<u32, u32> filled;  // buffer -> the most its base reached
    for (int b = 0; b < n; b++) {
      const u32 data = bufs[b] - 4 + 16;
      const u32 base = *Ptr<u32>(bufs[b] + 4).c();  // the first unused byte
      const u32 length = *Ptr<u32>(bufs[b]).c();    // allocated-length
      u32& most = filled[bufs[b]];
      if (base > data) {
        most = std::max(most, std::min(base - data, length));
      }
      memset(Ptr<u8>(data).c(), 0, most);
    }
    return;
  }
  static bool warned = false;
  if (!warned) {
    warned = true;
    lg::warn("[fingerprint] the DMA chain isn't in a display frame's buffers; they aren't zeroed");
  }
}

}  // namespace goal2c_runtime

#ifdef GOAL2C_MIXED_SUPPORTED
extern "C" u64 g2c_suspend_save(u64 thread64, u64 sp_host, u64 pc) {
  using namespace goal2c_runtime;
  u32 thread = (u32)thread64;
  u32 sp = (u32)(sp_host - (u64)g_ee_main_mem);
  u32 top = goal_field<u32>(thread, 28);
  if (top < sp || top - sp > 0x100000 || goal_field<s32>(thread, 32) < 12) {
    lg::die("[goal2c] native suspend: thread 0x{:x} with sp 0x{:x} and stack-top 0x{:x}", thread,
            sp, top);
  }
  goal_field<u32>(thread, 20) = (u32)pc;
  goal_field<u32>(thread, 24) = sp;
  // free the buffer of this thread's previous suspension
  if (int prev = susp_lookup(thread); prev >= 0) {
    susp_free((u32)prev);
  }
  u32 id;
  if (!g_susp_free.empty()) {
    id = g_susp_free.back();
    g_susp_free.pop_back();
  } else {
    id = (u32)g_susp.size();
    g_susp.emplace_back();
  }
  if (++g_susp_cookie == 0) {
    g_susp_cookie = 1;
  }
  auto& b = g_susp[id];
  b.cookie = g_susp_cookie;
  b.pid = thread_pid(thread);
  b.restored = 0;
  b.data.assign(g_ee_main_mem + sp, g_ee_main_mem + top);
  goal_field<u32>(thread, 124) = kSuspendMagic;
  goal_field<u32>(thread, 128) = id;
  goal_field<u32>(thread, 132) = b.cookie;
  g_susp_live++;
  g_susp_count++;
  g_susp_live_max = std::max(g_susp_live_max, g_susp_live);
  g_susp_bytes_max = std::max(g_susp_bytes_max, b.data.size());
  if ((g_susp_count & 0x3ffff) == 0) {
    lg::info("[goal2c] native suspend: {} suspensions, {} live (max {}), largest stack {} bytes",
             g_susp_count, g_susp_live, g_susp_live_max, g_susp_bytes_max);
  }
  goal_field<u32>(goal_field<u32>(thread, 4), L->proc_status) = g_sym_suspended;
  return (u64)g_ee_main_mem + sym_value(g_sym_kernel_sp);
}

namespace goal2c_runtime {
namespace {
//! GOAL2C_SCRUB_STACK (deterministic mode): zero the dead part of a thread's stack below sp. Only
//! on the two stacks processes share: *dram-stack* (from PROCESS_STACK_SIZE below its top, past a
//! temporary thread's cpu-thread there) and the fake scratchpad's stack; a process with a stack of
//! its own has its heap below it. Code that reads uninitialized stack ('stack-no-clear) then
//! reads zeros, not what other processes' frames left, which differs between C and goalc frames.
//! Seen at robocave-start: cam-los-spline-collide's C frame changed generic merc's packets later
//! in the frame. Called on each resume, and for Jak 3 also when a thread starts (reset-and-call,
//! with sp at the top): its temporary threads and hooks read host pointers that C++ functions
//! left on *dram-stack*, which differ from run to run.
void scrub_dead_stack(u32 top, u32 sp) {
  static const bool scrub = std::getenv("GOAL2C_SCRUB_STACK") != nullptr;
  if (!scrub || !deterministic_mode()) {
    return;
  }
  u32 lo = top;
  u32 dram = symbol_value("*dram-stack*");  // *kernel-dram-stack* is its top
  u32 spad = symbol_value("*fake-scratchpad-stack*");
  if (valid_goal(dram) && top == dram + L->dram_stack_size) {
    lo = top - L->process_stack_size + 0x200;
  } else if (spad && top == spad + L->spad_stack_top) {
    lo = spad + L->spad_stack_lo;
  }
  if (lo < sp && sp <= top) {
    // GOAL2C_SCRUB_BYTE=<n>: fill with n instead, to find code that reads dead stack (two runs
    // with different bytes differ where it does)
    static const int fill =
        std::getenv("GOAL2C_SCRUB_BYTE") ? std::atoi(std::getenv("GOAL2C_SCRUB_BYTE")) : 0;
    memset(g_ee_main_mem + lo, fill, sp - lo);
  }
}
}  // namespace
}  // namespace goal2c_runtime

extern "C" u64 g2c_resume_restore(u64 thread64, u64 kernel_sp) {
  using namespace goal2c_runtime;
  u32 thread = (u32)thread64;
  sym_value(g_sym_kernel_sp) = (u32)(kernel_sp - (u64)g_ee_main_mem);
  u32 sp = goal_field<u32>(thread, 24);
  u32 top = goal_field<u32>(thread, 28);
  u64 restored = 0;
  scrub_dead_stack(top, sp);
  if (sp < top) {
    restored = 1;
    int id = susp_lookup(thread);
    if (id < 0 || g_susp[id].data.size() != top - sp) {
      lg::die(
          "[goal2c] native resume: thread 0x{:x} (sp 0x{:x}, stack-top 0x{:x}) has no valid "
          "saved stack (area magic {:x} id {} cookie {})",
          thread, sp, top, goal_field<u32>(thread, 124), goal_field<u32>(thread, 128),
          goal_field<u32>(thread, 132));
    }
    memcpy(g_ee_main_mem + sp, g_susp[id].data.data(), top - sp);
    if (g_susp[id].restored++ > 0 && g_susp_double_resume++ < 20) {
      lg::warn("[goal2c] native resume: thread 0x{:x} resumes again from the same suspension",
               thread);
    }
  }
  u32 proc = goal_field<u32>(thread, 4);
  goal_field<u32>(proc, L->proc_top_thread) = thread;
  goal_field<u32>(proc, L->proc_status) = g_sym_running;
  return restored;
}
#endif
