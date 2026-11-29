// Adapted from jak-vita's vita/src/log.cpp (https://github.com/Diegoio68/jak-vita, ISC license).
#include "log.h"

#include <cstdarg>
#include <cstdio>

#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>

namespace vita_log {

namespace {
FILE* g_file = nullptr;
}

void open(const char* path) {
  sceIoMkdir("ux0:data", 0777);
  sceIoMkdir("ux0:data/opengoal", 0777);
  g_file = std::fopen(path, "w");
}

void close() {
  if (g_file) {
    std::fclose(g_file);
    g_file = nullptr;
  }
}

void log(const char* fmt, ...) {
  char buf[1024];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);

  unsigned ms = (unsigned)(sceKernelGetProcessTimeWide() / 1000);
  std::printf("[%7u] %s\n", ms, buf);
  std::fflush(stdout);
  if (g_file) {
    std::fprintf(g_file, "[%7u] %s\n", ms, buf);
    std::fflush(g_file);  // keep what was written if the app crashes
  }
}

}  // namespace vita_log
