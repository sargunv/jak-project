/*!
 * @file vita_mips2c.cpp
 * mips2c functions called from native GOAL code on the Vita (see vita_kernel.h).
 */

#include <alloca.h>

#include "game/kernel/common/kscheme.h"
#include "game/mips2c/mips2c_private.h"
#include "game/vita/vita_kernel.h"

namespace vita_kernel {

//! As _mips2c_call_arm64: the ExecutionContext on the stack with its GOAL address in the MIPS sp,
//! and the function's own stack (stack_size bytes) below it.
u64 run_mips2c(Mips2CExec exec, u32 stack_size, const u64* args) {
  using namespace Mips2C;
  const u32 room = (stack_size + 15) & ~15u;
  u8* block = (u8*)alloca(room + sizeof(ExecutionContext) + 16);
  auto* c = (ExecutionContext*)(((uintptr_t)block + room + 15) & ~(uintptr_t)15);
  const int arg_regs[8] = {a0, a1, a2, a3, t0, t1, t2, t3};
  for (int i = 0; i < 8; i++) {
    c->gprs[arg_regs[i]].du64[0] = args[i];
  }
  c->gprs[s6].du64[0] = g2c_pp;
  c->gprs[Gpr::s7].du64[0] = ::s7.offset;
  c->gprs[sp].du64[0] = (u64)((u8*)c - g_ee_main_mem);
  exec(c);
  return c->gprs[v0].du64[0];
}

}  // namespace vita_kernel
