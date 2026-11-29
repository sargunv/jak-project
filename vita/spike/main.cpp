// Phase 0 spikes for the Vita port (docs/vita/ROADMAP.md). Logs to ux0:data/opengoal/spike.log.
//
// 1. Memory: how much of each kind of memory the app can allocate (main user memory, physically
//    contiguous memory, CDRAM), whether one block can hold the 128 MB of GOAL memory
//    (EE_MAIN_MEM_SIZE), and what the system reports. The same app is packaged twice, without and
//    with the extended memory attribute in param.sfo (ATTRIBUTE2=12), to compare.
// 2. Executable memory: whether the app can map memory, write ARM and Thumb code into it and run
//    it, the way homebrew JITs do (sceKernelAllocMemBlockForVM and the VM domain calls). This is
//    the last step, since a failure can crash the app.
//
// Each result is a line "RESULT <key> <value>", for scripts to read.

#include <cstdint>
#include <cstring>

#include "../common/log.h"
#include <psp2/appmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

using vita_log::log;

// A small newlib heap, so the memory probes see what the heap would otherwise take. The game will
// set its own.
extern "C" {
int _newlib_heap_size_user = 16 * 1024 * 1024;
}

namespace {

constexpr SceSize MB = 1024 * 1024;
constexpr SceSize kGoalMemSize = 128 * MB;  // EE_MAIN_MEM_SIZE in common/goal_constants.h

struct Kind {
  const char* key;
  SceKernelMemBlockType type;
};

const Kind kKinds[] = {
    {"user_rw", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW},
    {"phycont", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW},
    {"cdram", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW},
};

SceUID try_alloc(SceKernelMemBlockType type, SceSize size) {
  return sceKernelAllocMemBlock("spike", type, size, nullptr);
}

// The largest block of `type` that allocates now, in whole MB (binary search).
SceSize largest_block_mb(SceKernelMemBlockType type) {
  SceSize lo = 0, hi = 513;  // lo always allocates, hi never does (the Vita has 512 MB)
  while (hi - lo > 1) {
    SceSize mid = (lo + hi) / 2;
    SceUID uid = try_alloc(type, mid * MB);
    if (uid >= 0) {
      sceKernelFreeMemBlock(uid);
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return lo;
}

// Allocates the largest blocks of `type` until no whole MB is left, then frees them all.
void probe(const Kind& kind) {
  SceUID held[64];
  int count = 0;
  SceSize total = 0, first = 0;
  // Vita3K doesn't enforce the CDRAM and phycont budgets, so stop at the Vita's 512 MB.
  while (count < 64 && total < 512) {
    SceSize mb = largest_block_mb(kind.type);
    if (mb == 0) {
      break;
    }
    SceUID uid = try_alloc(kind.type, mb * MB);
    if (uid < 0) {
      break;
    }
    if (count == 0) {
      first = mb;
    }
    held[count++] = uid;
    total += mb;
  }
  for (int i = 0; i < count; i++) {
    sceKernelFreeMemBlock(held[i]);
  }
  log("RESULT %s_largest_block_mb %u", kind.key, (unsigned)first);
  log("RESULT %s_total_mb %u", kind.key, (unsigned)total);
  log("RESULT %s_blocks %d", kind.key, count);
}

void report_free(const char* when) {
  SceKernelFreeMemorySizeInfo info{};
  info.size = sizeof(info);
  int ret = sceKernelGetFreeMemorySize(&info);
  log("free memory %s: ret=0x%08x user=%d KB cdram=%d KB phycont=%d KB", when, (unsigned)ret,
      info.size_user / 1024, info.size_cdram / 1024, info.size_phycont / 1024);
}

void memory_spike() {
  SceAppMgrBudgetInfo budget{};
  budget.size = sizeof(budget);
  int ret = sceAppMgrGetBudgetInfo(&budget);
  log("budget: ret=0x%08x mode=%d user_rw total=%u KB free=%u KB extra allowed=%d total=%u KB "
      "free=%u KB phycont total=%u KB free=%u KB cdram total=%u KB free=%u KB",
      (unsigned)ret, budget.app_mode, budget.total_user_rw_mem / 1024, budget.free_user_rw / 1024,
      budget.extra_mem_allowed, budget.total_extra_mem / 1024, budget.free_extra_mem / 1024,
      budget.total_phycont_mem / 1024, budget.free_phycont_mem / 1024,
      budget.total_cdram_mem / 1024, budget.free_cdram_mem / 1024);
  log("RESULT budget_ret 0x%08x", (unsigned)ret);
  if (ret >= 0) {
    log("RESULT budget_user_rw_total_mb %u", budget.total_user_rw_mem / MB);
    log("RESULT budget_extra_allowed %d", budget.extra_mem_allowed);
  }
  report_free("at start");
  log("RESULT newlib_heap_mb %d", _newlib_heap_size_user / (int)MB);

  for (const Kind& kind : kKinds) {
    probe(kind);
  }

  // GOAL memory as one block, as the runtime allocates it, and what is left beside it.
  SceUID goal = try_alloc(SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, kGoalMemSize);
  log("RESULT goal_mem_128mb_block %s", goal >= 0 ? "yes" : "no");
  if (goal >= 0) {
    void* base = nullptr;
    sceKernelGetMemBlockBase(goal, &base);
    log("GOAL memory block at %p", base);
    log("RESULT user_rw_left_beside_goal_mb %u",
        (unsigned)largest_block_mb(SCE_KERNEL_MEMBLOCK_TYPE_USER_RW));
    report_free("with GOAL memory allocated");
    sceKernelFreeMemBlock(goal);
  }
}

using IntFn = int (*)(int, int);

// Calls code at `addr` (bit 0 set for Thumb) and logs whether it returned `expected`.
bool check_call(const char* key, uintptr_t addr, int a, int b, int expected) {
  int got = reinterpret_cast<IntFn>(addr)(a, b);
  log("RESULT %s %s (got %d, expected %d)", key, got == expected ? "pass" : "FAIL", got, expected);
  return got == expected;
}

void jit_spike() {
  // 16 MB is the documented limit for code blocks. Vita3K counts a block against it until
  // sceKernelFreeMemBlockForVM, which vitasdk doesn't export, so the block is never freed and
  // probed sizes would leak: allocate once, then see whether more fits beside it.
  constexpr SceSize kSize = 16 * MB;
  SceUID block = sceKernelAllocMemBlockForVM("spike-jit", kSize);
  log("RESULT jit_alloc_for_vm_16mb %s (0x%08x)", block >= 0 ? "pass" : "FAIL", (unsigned)block);
  if (block < 0) {
    return;
  }
  SceUID more = sceKernelAllocMemBlockForVM("spike-jit-more", 1 * MB);
  log("RESULT jit_alloc_for_vm_another_1mb %s (0x%08x)", more >= 0 ? "yes" : "no", (unsigned)more);

  void* base = nullptr;
  int ret = sceKernelGetMemBlockBase(block, &base);
  log("VM block base %p (ret 0x%08x)", base, (unsigned)ret);
  auto* code = static_cast<uint32_t*>(base);

  // ARM: mov r0, #42; bx lr
  ret = sceKernelOpenVMDomain();
  log("open VM domain: 0x%08x", (unsigned)ret);
  code[0] = 0xE3A0002A;
  code[1] = 0xE12FFF1E;
  ret = sceKernelCloseVMDomain();
  log("close VM domain: 0x%08x", (unsigned)ret);
  ret = sceKernelSyncVMDomain(block, base, 4096);
  log("sync VM domain: 0x%08x", (unsigned)ret);
  log("calling ARM code");
  check_call("jit_arm_const", reinterpret_cast<uintptr_t>(code), 0, 0, 42);

  // Rewrite the same code, which only works if the instruction cache is synced:
  // add r0, r0, r1; bx lr
  sceKernelOpenVMDomain();
  code[0] = 0xE0800001;
  sceKernelCloseVMDomain();
  sceKernelSyncVMDomain(block, base, 4096);
  check_call("jit_arm_rewrite", reinterpret_cast<uintptr_t>(code), 40, 2, 42);

  // Thumb-2: subs r0, r0, r1; bx lr, at an offset, called with bit 0 set.
  auto* thumb = reinterpret_cast<uint16_t*>(code + 64);
  sceKernelOpenVMDomain();
  thumb[0] = 0x1A40;
  thumb[1] = 0x4770;
  sceKernelCloseVMDomain();
  sceKernelSyncVMDomain(block, thumb, 4);
  check_call("jit_thumb", reinterpret_cast<uintptr_t>(thumb) | 1, 50, 8, 42);

  // Code at the end of the block, to check all 16 MB is executable.
  uint32_t* last = code + kSize / 4 - 2;
  sceKernelOpenVMDomain();
  last[0] = 0xE3A0002A;
  last[1] = 0xE12FFF1E;
  sceKernelCloseVMDomain();
  sceKernelSyncVMDomain(block, last, 8);
  check_call("jit_block_end", reinterpret_cast<uintptr_t>(last), 0, 0, 42);
}

}  // namespace

int main() {
  vita_log::open(SPIKE_LOG);
  log("spike: built %s %s", __DATE__, __TIME__);
  memory_spike();
  jit_spike();
  log("spike: done");
  vita_log::close();
  sceKernelExitProcess(0);
  return 0;
}
