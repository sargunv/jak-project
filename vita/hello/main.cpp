// A tiny Vita app that checks the toolchain and the emulator: it starts vitaGL, draws a test
// pattern for a few seconds and logs to ux0:data/opengoal/hello.log.
//
// The pattern is drawn with scissored glClear calls only. vitaGL compiles shaders at runtime with
// libshacccg.suprx, which a console has to provide (see docs/vita/README.md), and clears need no
// shaders, so this runs on any Vita3K.
//
// Based on jak-vita's vita/src/main.cpp (https://github.com/Diegoio68/jak-vita, ISC license).

#include <cstdint>
#include <vitaGL.h>

#include "../common/log.h"
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>

using vita_log::log;

namespace {

constexpr int kWidth = 960;
constexpr int kHeight = 544;
constexpr int kRunSeconds = 10;

bool file_exists(const char* path) {
  SceIoStat st;
  return sceIoGetstat(path, &st) >= 0;
}

void fill(int x, int y, int w, int h, float r, float g, float b) {
  glScissor(x, y, w, h);
  glClearColor(r, g, b, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
}

void draw_frame(uint32_t frame) {
  glDisable(GL_SCISSOR_TEST);
  glClearColor(0.05f, 0.05f, 0.10f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  // Four quadrants in red, green, blue and white, so a screenshot shows the orientation.
  constexpr int m = 40, w = kWidth / 2 - 2 * m, h = kHeight / 2 - 2 * m;
  fill(m, kHeight / 2 + m, w, h, 0.9f, 0.1f, 0.1f);               // top left
  fill(kWidth / 2 + m, kHeight / 2 + m, w, h, 0.1f, 0.8f, 0.1f);  // top right
  fill(m, m, w, h, 0.1f, 0.2f, 0.9f);                             // bottom left
  fill(kWidth / 2 + m, m, w, h, 0.9f, 0.9f, 0.9f);                // bottom right
  // A bar that sweeps across the middle, to show frames advance.
  fill((int)(frame * 4 % kWidth), kHeight / 2 - 8, 64, 16, 1.0f, 0.6f, 0.0f);
  glDisable(GL_SCISSOR_TEST);
}

}  // namespace

int main() {
  vita_log::open("ux0:data/opengoal/hello.log");
  log("hello: built %s %s", __DATE__, __TIME__);
  log("hello: CPU %d MHz, GPU %d MHz, bus %d MHz", scePowerGetArmClockFrequency(),
      scePowerGetGpuClockFrequency(), scePowerGetBusClockFrequency());
  const bool shacccg =
      file_exists("ur0:data/libshacccg.suprx") || file_exists("ur0:data/external/libshacccg.suprx");
  log("hello: libshacccg.suprx %s", shacccg ? "found" : "not found");

  // Explicit pool sizes: vglInitExtended sizes them from sceAppMgrGetBudgetInfo, which Vita3K
  // stubs. The return value isn't success: GL_TRUE means vitaGL had to lower the resolution.
  constexpr int MB = 1024 * 1024;
  if (vglInitWithCustomSizes(4 * MB, kWidth, kHeight, 16 * MB, 16 * MB, 4 * MB, 1 * MB,
                             SCE_GXM_MULTISAMPLE_NONE)) {
    log("hello: vitaGL lowered the resolution below %dx%d", kWidth, kHeight);
  }
  log("hello: GL_VENDOR=%s GL_RENDERER=%s GL_VERSION=%s", (const char*)glGetString(GL_VENDOR),
      (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));

  sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);
  const SceUInt64 start = sceKernelGetProcessTimeWide();
  SceUInt64 window_start = start;
  uint32_t frame = 0, window_frames = 0;
  for (;;) {
    SceCtrlData pad{};
    sceCtrlPeekBufferPositive(0, &pad, 1);
    if (pad.buttons & SCE_CTRL_START) {
      log("hello: START pressed");
      break;
    }

    draw_frame(frame);
    vglSwapBuffers(GL_FALSE);
    frame++;
    window_frames++;
    if (frame == 1) {
      log("hello: first frame drawn");
    }

    const SceUInt64 now = sceKernelGetProcessTimeWide();
    if (now - window_start >= 2000000) {
      log("hello: frames=%u fps=%.1f", (unsigned)frame,
          window_frames * 1e6 / (double)(now - window_start));
      window_frames = 0;
      window_start = now;
    }
    if (now - start >= kRunSeconds * 1000000ull) {
      break;
    }
  }

  log("hello: done after %u frames", (unsigned)frame);
  vita_log::close();
  sceKernelExitProcess(0);
  return 0;
}
