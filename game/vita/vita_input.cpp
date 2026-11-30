/*!
 * @file vita_input.cpp
 * The PS2 pad on the Vita (vita_input.h).
 *
 * SceCtrl reports its buttons in the PS2 pad's bit order (select, L3, R3, start, the d-pad, L2, R2,
 * L1, R1, triangle, circle, cross, square), so most bits pass through. A Vita's shoulder buttons
 * report as L2 and R2 (SCE_CTRL_LTRIGGER, RTRIGGER), and Jak's shoulder buttons are L1 and R1, so
 * they become L1 and R1. The rear touchpad's quarters give what's left: L2 and R2 on the upper
 * half, L3 and R3 on the lower half, left and right. Sticks map directly (0-255, 128 centered, y 0
 * up, as the PS2's); the game applies its own dead zone. No pressure (the game asks for none).
 *
 * The command channel's `ctrl` replaces the SceCtrl sample and the rear touches that go through
 * this mapping (checks of the mapping itself); its `pad` replaces the PS2 pad after it.
 *
 * This reads SceCtrl directly instead of through SDL3's Vita gamepad, because SDL's gamepads live
 * in the input manager, which belongs to the display, and the runtime has none yet. With a display,
 * the input manager reads the pad and only injected input comes from here.
 */

#include "vita_input.h"

#include <cstring>
#include <mutex>

#include "common/log/log.h"

#include "game/kernel/common/kernel_types.h"
#include <psp2/ctrl.h>
#include <psp2/touch.h>

#include "fmt/format.h"

namespace vita_input {
namespace {

const char* kButtonNames[16] = {"select",   "l3",     "r3", "start", "up", "right",
                                "down",     "left",   "l2", "r2",    "l1", "r1",
                                "triangle", "circle", "x",  "square"};

constexpr u16 kL2 = 1 << 8, kR2 = 1 << 9, kL1 = 1 << 10, kR1 = 1 << 11, kL3 = 1 << 1, kR3 = 1 << 2;

struct Injected {
  bool on = false;
  u16 buttons = 0;
  u8 lx = 128, ly = 128, rx = 128, ry = 128;
  int frames = -1;
};

std::mutex g_mutex;
Injected g_injected;
// a SceCtrl sample (buttons and sticks) and rear touches that replace what the Vita reads
Controls g_controls;
bool g_controls_on = false;
int g_controls_frames = -1;
// pad 0 as the game last read it
Injected g_last_read;
bool g_init = false;
SceTouchPanelInfo g_back{};

void init() {
  g_init = true;
  sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
  sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);
  if (sceTouchGetPanelInfo(SCE_TOUCH_PORT_BACK, &g_back) < 0 || g_back.maxAaX <= g_back.minAaX) {
    // the rear panel's usual active area
    g_back.minAaX = 0;
    g_back.minAaY = 108;
    g_back.maxAaX = 1919;
    g_back.maxAaY = 889;
  }
  lg::info("[vita] pad: SceCtrl, rear touch {}x{} to {}x{} for L2/R2 (upper) and L3/R3 (lower)",
           g_back.minAaX, g_back.minAaY, g_back.maxAaX, g_back.maxAaY);
}

//! What the Vita's controls read now.
bool sample(Controls* c) {
  SceCtrlData ctrl{};
  if (sceCtrlPeekBufferPositive(0, &ctrl, 1) < 0) {
    return false;
  }
  c->buttons = ctrl.buttons;
  c->lx = ctrl.lx;
  c->ly = ctrl.ly;
  c->rx = ctrl.rx;
  c->ry = ctrl.ry;
  c->touches.clear();
  SceTouchData touch{};
  if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &touch, 1) >= 1) {
    for (u32 i = 0; i < touch.reportNum && i < SCE_TOUCH_MAX_REPORT; i++) {
      c->touches.push_back({touch.report[i].x, touch.report[i].y});
    }
  }
  return true;
}

void read_controls(CPadInfo* cpad) {
  if (!g_init) {
    init();
  }
  Controls c;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_controls_on) {
      c = g_controls;
      if (g_controls_frames > 0 && --g_controls_frames == 0) {
        g_controls_on = false;
      }
    }
  }
  if (c.buttons == ~0u && !sample(&c)) {
    return;
  }
  map_controls(c, cpad);
}

}  // namespace

void map_controls(const Controls& c, CPadInfo* cpad) {
  const u32 b = c.buttons;
  u16 out = (u16)(b & 0xf0ff);  // select, L3, R3, start, d-pad, triangle, circle, cross, square
  if (b & (SCE_CTRL_LTRIGGER | SCE_CTRL_L1)) {
    out |= kL1;
  }
  if (b & (SCE_CTRL_RTRIGGER | SCE_CTRL_R1)) {
    out |= kR1;
  }
  const int mid_x = (g_back.minAaX + g_back.maxAaX) / 2;
  const int mid_y = (g_back.minAaY + g_back.maxAaY) / 2;
  for (const auto& [x, y] : c.touches) {
    const bool left = x < mid_x;
    const bool upper = y < mid_y;
    out |= upper ? (left ? kL2 : kR2) : (left ? kL3 : kR3);
  }
  cpad->button0 = out;
  cpad->leftx = c.lx;
  cpad->lefty = c.ly;
  cpad->rightx = c.rx;
  cpad->righty = c.ry;
  memset(cpad->abutton, 0, sizeof(cpad->abutton));
}


void read_pad(int port, CPadInfo* cpad, bool have_display) {
  if (port == 0 && !have_display) {
    read_controls(cpad);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (port != 0) {
    return;
  }
  if (!g_injected.on) {
    g_last_read = {true, cpad->button0, cpad->leftx, cpad->lefty, cpad->rightx, cpad->righty, 0};
    return;
  }
  cpad->button0 = g_injected.buttons;
  cpad->leftx = g_injected.lx;
  cpad->lefty = g_injected.ly;
  cpad->rightx = g_injected.rx;
  cpad->righty = g_injected.ry;
  memset(cpad->abutton, 0, sizeof(cpad->abutton));
  g_last_read = {true, cpad->button0, cpad->leftx, cpad->lefty, cpad->rightx, cpad->righty, 0};
  if (g_injected.frames > 0 && --g_injected.frames == 0) {
    g_injected = Injected();
  }
}

void inject_controls(const Controls& c, int frames) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_controls = c;
  g_controls_on = frames != 0;
  g_controls_frames = frames;
}

void inject(u16 buttons, u8 lx, u8 ly, u8 rx, u8 ry, int frames) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_injected.on = frames != 0;
  g_injected.buttons = buttons;
  g_injected.lx = lx;
  g_injected.ly = ly;
  g_injected.rx = rx;
  g_injected.ry = ry;
  g_injected.frames = frames;
}

void release() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_injected = Injected();
  g_controls_on = false;
}

namespace {
std::string button_names(u16 buttons) {
  std::string names;
  for (int i = 0; i < 16; i++) {
    if (buttons & (1 << i)) {
      names += (names.empty() ? "" : "+") + std::string(kButtonNames[i]);
    }
  }
  return names.empty() ? "-" : names;
}
}  // namespace

std::string last_read() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_last_read.on) {
    return "none";
  }
  return fmt::format("{} {} {} {} {}", button_names(g_last_read.buttons), g_last_read.lx,
                     g_last_read.ly, g_last_read.rx, g_last_read.ry);
}

bool parse_buttons(const std::string& text, u16* buttons) {
  *buttons = 0;
  if (text == "-") {
    return true;
  }
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find('+', pos);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string name = text.substr(pos, end - pos);
    bool found = false;
    for (int i = 0; i < 16; i++) {
      if (name == kButtonNames[i]) {
        *buttons |= (u16)(1 << i);
        found = true;
      }
    }
    if (!found) {
      return false;
    }
    pos = end + 1;
  }
  return true;
}

std::string describe() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_controls_on) {
    return fmt::format("controls #x{:x} {} {} {} {} touches {} frames {}", g_controls.buttons,
                       g_controls.lx, g_controls.ly, g_controls.rx, g_controls.ry,
                       g_controls.touches.size(), g_controls_frames);
  }
  if (!g_injected.on) {
    return "off";
  }
  return fmt::format("{} {} {} {} {} frames {}", button_names(g_injected.buttons), g_injected.lx,
                     g_injected.ly, g_injected.rx, g_injected.ry, g_injected.frames);
}

}  // namespace vita_input
