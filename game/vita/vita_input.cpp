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

u16 rear_touch_buttons() {
  SceTouchData touch{};
  if (sceTouchPeek(SCE_TOUCH_PORT_BACK, &touch, 1) < 1) {
    return 0;
  }
  u16 out = 0;
  const int mid_x = (g_back.minAaX + g_back.maxAaX) / 2;
  const int mid_y = (g_back.minAaY + g_back.maxAaY) / 2;
  for (u32 i = 0; i < touch.reportNum && i < SCE_TOUCH_MAX_REPORT; i++) {
    const bool left = touch.report[i].x < mid_x;
    const bool upper = touch.report[i].y < mid_y;
    out |= upper ? (left ? kL2 : kR2) : (left ? kL3 : kR3);
  }
  return out;
}

void read_controls(CPadInfo* cpad) {
  if (!g_init) {
    init();
  }
  SceCtrlData ctrl{};
  if (sceCtrlPeekBufferPositive(0, &ctrl, 1) < 0) {
    return;
  }
  u32 b = ctrl.buttons;
  u16 out = (u16)(b & 0xf0ff);  // select, L3, R3, start, d-pad, triangle, circle, cross, square
  if (b & (SCE_CTRL_LTRIGGER | SCE_CTRL_L1)) {
    out |= kL1;
  }
  if (b & (SCE_CTRL_RTRIGGER | SCE_CTRL_R1)) {
    out |= kR1;
  }
  out |= rear_touch_buttons();
  cpad->button0 = out;
  cpad->leftx = ctrl.lx;
  cpad->lefty = ctrl.ly;
  cpad->rightx = ctrl.rx;
  cpad->righty = ctrl.ry;
  memset(cpad->abutton, 0, sizeof(cpad->abutton));
}

}  // namespace

void read_pad(int port, CPadInfo* cpad, bool have_display) {
  if (port == 0 && !have_display) {
    read_controls(cpad);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (port != 0 || !g_injected.on) {
    return;
  }
  cpad->button0 = g_injected.buttons;
  cpad->leftx = g_injected.lx;
  cpad->lefty = g_injected.ly;
  cpad->rightx = g_injected.rx;
  cpad->righty = g_injected.ry;
  memset(cpad->abutton, 0, sizeof(cpad->abutton));
  if (g_injected.frames > 0 && --g_injected.frames == 0) {
    g_injected = Injected();
  }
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
  if (!g_injected.on) {
    return "off";
  }
  std::string names;
  for (int i = 0; i < 16; i++) {
    if (g_injected.buttons & (1 << i)) {
      names += (names.empty() ? "" : "+") + std::string(kButtonNames[i]);
    }
  }
  return fmt::format("{} {} {} {} {} frames {}", names.empty() ? "-" : names, g_injected.lx,
                     g_injected.ly, g_injected.rx, g_injected.ry, g_injected.frames);
}

}  // namespace vita_input
