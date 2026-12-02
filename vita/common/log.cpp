// Adapted from jak-vita's vita/src/log.cpp (https://github.com/Diegoio68/jak-vita, ISC license).
#include "log.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>

namespace vita_log {

namespace {
char g_path[256] = "";
}

void open(const char* path) {
  sceIoMkdir("ux0:data", 0777);
  sceIoMkdir("ux0:data/opengoal", 0777);
  std::snprintf(g_path, sizeof(g_path), "%s", path);
  SceUID fd = sceIoOpen(g_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) {
    sceIoClose(fd);
  }
}

void close() {
  g_path[0] = 0;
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
  if (g_path[0]) {
    // Each line opens and closes the file, so it's on the disk even if the app or Vita3K crashes
    // (Vita3K buffers writes to open files on the host).
    char line[1100];
    int len = std::snprintf(line, sizeof(line), "[%7u] %s\n", ms, buf);
    SceUID fd = sceIoOpen(g_path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (fd >= 0) {
      sceIoWrite(fd, line, len < (int)sizeof(line) ? len : (int)sizeof(line) - 1);
      sceIoClose(fd);
    }
  }
}

}  // namespace vita_log
