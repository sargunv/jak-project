#pragma once

/*!
 * @file vita_input.h
 * The PS2 pad on the Vita: SceCtrl's buttons and sticks, the rear touchpad for the buttons a Vita
 * lacks, and pad input injected by the command channel (docs/vita/README.md, "Input").
 */

#include <string>
#include <utility>
#include <vector>

#include "common/common_types.h"

struct CPadInfo;

namespace vita_input {

//! Fills the game's pad 0 from the Vita's controls (with a display too: they replace what SDL's
//! input manager read, so the mapping below is the one in use), then applies injected input.
//! Called by scePadRead.
void read_pad(int port, CPadInfo* cpad);

//! The command channel's `pad`: hold these PS2 buttons (bit i is button i of the PS2 pad, as in
//! CPadInfo::button0) and stick positions (0-255, 128 centered; y 0 is up) on pad 0 for `frames`
//! pad reads (-1: until released). It replaces what the Vita's controls give.
void inject(u16 buttons, u8 lx, u8 ly, u8 rx, u8 ry, int frames);

//! A sample of the Vita's controls: SceCtrl's buttons (SCE_CTRL_*) and sticks, and the rear
//! touchpad's touches (its panel coordinates). buttons ~0 means "read the Vita's".
struct Controls {
  u32 buttons = ~0u;
  u8 lx = 128, ly = 128, rx = 128, ry = 128;
  std::vector<std::pair<int, int>> touches;
};

//! The Vita's controls as the PS2 pad: SceCtrl's bits pass through, the shoulders become L1 and
//! R1, and the rear touchpad's quarters L2, R2 (upper) and L3, R3 (lower).
void map_controls(const Controls& c, CPadInfo* cpad);

//! The command channel's `ctrl`: this sample replaces what the Vita's controls read for `frames`
//! pad reads (-1: until released), and goes through map_controls as theirs would.
void inject_controls(const Controls& c, int frames);

//! Pad 0 as the game last read it: buttons ("l1+x", "-") and sticks, or "none".
std::string last_read();

//! Back to the Vita's controls.
void release();

//! "x+square" or "-" to button bits; false on an unknown name.
bool parse_buttons(const std::string& text, u16* buttons);

//! What's injected now, for the command channel ("off" when nothing is).
std::string describe();

}  // namespace vita_input
