#pragma once

/*!
 * @file vita_commands.h
 * The Vita runtime's command channel: commands from ux0:data/opengoal/cmd/in.txt instead of
 * compiled REPL forms (see vita_commands.cpp).
 */

namespace vita_commands {
//! Called by the kernel loop before each dispatch: runs the commands waiting, if any.
void poll();
}  // namespace vita_commands
