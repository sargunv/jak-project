// The bench on the Vita (OGVT00004): logs to ux0:data/opengoal/bench.log and exits. See bench.c.
#include <cstdarg>
#include <cstdio>

#include "bench.h"

#include "../common/log.h"
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>

extern "C" {

uint64_t bench_now_us(void) {
  return sceKernelGetProcessTimeWide();
}

void bench_log(const char* fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  vita_log::log("%s", line);
}
}

int main() {
  vita_log::open("ux0:data/opengoal/bench.log");
  vita_log::log("goal2c bench (C against LLVM IR), Vita");
  // the clock a game would ask for (the default is 333 MHz)
  scePowerSetArmClockFrequency(444);
  vita_log::log("CPU %d MHz, bus %d MHz", scePowerGetArmClockFrequency(),
                scePowerGetBusClockFrequency());
  int rc = bench_run(0);
  vita_log::close();
  sceKernelExitProcess(rc);
  return rc;
}
