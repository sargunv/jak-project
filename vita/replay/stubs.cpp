// What the renderer uses from the rest of the runtime, for the replay app, which has no game.
// The desktop gets these from game/graphics/gfx.cpp, screenshot.cpp and the kernel.

#include <cstdio>
#include <cstdlib>
#include <string>

#include "game/graphics/gfx.h"
#include "game/graphics/screenshot.h"

namespace Gfx {
GfxGlobalSettings g_global_settings;
game_settings::DebugSettings g_debug_settings;
}  // namespace Gfx

static ScreenShotSettings replay_screenshot_settings = {960, 544, 1, "replay"};
ScreenShotSettings* g_screen_shot_settings = &replay_screenshot_settings;
bool g_want_screenshot = false;

// the kernel's profiling hook for VIF interrupts
void vif_interrupt_callback(int) {}

std::string get_env(const std::string& name) {
  const char* value = std::getenv(name.c_str());
  return value ? value : "";
}

// fmt locks FILE streams; newlib on the Vita has no locking for them.
extern "C" void flockfile(FILE*) {}
extern "C" void funlockfile(FILE*) {}

// DebugSettings' key bindings, which the replay never reads
#include "game/system/hid/input_bindings.h"
InputModifiers::InputModifiers(const u16) {}

#ifdef OG_VITA_GL_TRACE
#include <cstdarg>

#include "../common/log.h"
void og_vita_gl_trace(const char* fmt, ...) {
  char buf[512];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  vita_log::log("gl: %s", buf);
}
#endif

#ifdef OG_VITA_GL_TRACE
// and allocations of 1 MB or more, to see what the renderer reserves
#include <new>
extern std::string g_current_renderer;
void* operator new(std::size_t size) {
  void* p = std::malloc(size ? size : 1);
  if (!p) {
    throw std::bad_alloc();
  }
  if (size >= 1024 * 1024) {
    vita_log::log("alloc: %u KB at %p in %s", (unsigned)(size / 1024), p,
                  g_current_renderer.c_str());
  }
  return p;
}
void operator delete(void* p) noexcept {
  std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
  std::free(p);
}
#endif

// The loader's memory log (game/vita/vita_display.cpp in the game runtime)
#include <malloc.h>

#include "../common/log.h"
#include "game/graphics/gl.h"
namespace vita {
void log_gl_memory(const char* when) {
  size_t static_buffers, stream_buffers, textures, video, heap, pools;
  og_vita_gl_memory(&static_buffers, &stream_buffers, &textures);
  og_vita_gl_buffer_places(&video, &heap, &pools);
  constexpr size_t MB = 1024 * 1024;
  vita_log::log(
      "memory (%s): heap used %u MB; vitaGL holds %u MB static buffers, %u MB stream "
      "buffers (%u MB in video memory, %u MB in the heap), %u MB textures",
      when, (unsigned)(mallinfo().uordblks / MB), (unsigned)(static_buffers / MB),
      (unsigned)(stream_buffers / MB), (unsigned)(video / MB), (unsigned)(heap / MB),
      (unsigned)(textures / MB));
}
}  // namespace vita

// vitaGL's allocations it gave up on, which the loader checks (game/vita/vita_display.cpp counts
// them in the game runtime; the replay app doesn't)
extern "C" unsigned og_vitagl_failed_allocations() {
  return 0;
}

// The game runtime's level heap (game/vita/vita_platform.cpp): the replay app's allocations all
// come from newlib's heap
#include "game/vita/vita_platform.h"
namespace vita {
void use_level_heap() {}
LevelAllocations::LevelAllocations() {}
LevelAllocations::~LevelAllocations() {}
}  // namespace vita

// the game the renderer draws (game/runtime.cpp); main.cpp sets it from the capture
#include "common/versions/versions.h"
GameVersion g_game_version = GameVersion::Jak1;
