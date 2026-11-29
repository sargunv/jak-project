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
