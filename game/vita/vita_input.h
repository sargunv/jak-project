#pragma once

/*!
 * @file vita_input.h
 * The PS2 pad on the Vita: SceCtrl's buttons and sticks, the rear touchpad for the buttons a Vita
 * lacks, and pad input injected by the command channel (docs/vita/README.md, "Input").
 */

#include <string>

#include "common/common_types.h"

struct CPadInfo;

namespace vita_input {

//! Fills the game's pad 0 from the Vita's controls unless there's a display (whose input manager
//! read the pad already), then applies injected input to any port. Called by scePadRead.
void read_pad(int port, CPadInfo* cpad, bool have_display);

//! The command channel's `pad`: hold these PS2 buttons (bit i is button i of the PS2 pad, as in
//! CPadInfo::button0) and stick positions (0-255, 128 centered; y 0 is up) on pad 0 for `frames`
//! pad reads (-1: until released). It replaces what the Vita's controls give.
void inject(u16 buttons, u8 lx, u8 ly, u8 rx, u8 ry, int frames);

//! Back to the Vita's controls.
void release();

//! "x+square" or "-" to button bits; false on an unknown name.
bool parse_buttons(const std::string& text, u16* buttons);

//! What's injected now, for the command channel ("off" when nothing is).
std::string describe();

}  // namespace vita_input
