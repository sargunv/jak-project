#pragma once

/*!
 * @file vita_commands.h
 * The Vita runtime's command channel: commands from ux0:data/opengoal/cmd/in.txt instead of
 * compiled REPL forms (see vita_commands.cpp).
 */

#include <string>

namespace vita_commands {
//! Called by the kernel loop before each dispatch: runs the commands waiting, if any.
void poll();
//! For the heartbeat (another thread, so a racy read): kernel dispatches so far and the GOAL
//! process running now, to see where the game is stuck.
std::string status();
}  // namespace vita_commands
