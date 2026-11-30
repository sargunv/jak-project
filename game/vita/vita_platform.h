#pragma once

/*!
 * @file vita_platform.h
 * What the runtime needs from the PS Vita that the other platforms get from POSIX: memory, the
 * memory card's paths and logging. Only built for the Vita (docs/vita/README.md).
 */

#include <cstddef>
#include <vector>

#include "common/common_types.h"

namespace vita {

//! Where the game's data and the runtime's files live: ux0:data/opengoal (a Vita data bundle,
//! built on a desktop with `mise run vita:data`).
const char* data_dir();

//! GOAL memory: one block of main memory (sceKernelAllocMemBlock), zeroed by the caller.
u8* alloc_goal_memory(size_t size);
void free_goal_memory(u8* mem);

//! Free main memory now, in bytes, for the log.
size_t free_main_memory();

//! The largest block newlib's heap could allocate now (to 64 KB), for the log: its free memory
//! can be in pieces.
size_t largest_free_block();

//! A line on the console (stdout) and in <data_dir>/log/boot.log, for what happens before the
//! game's log opens, and crashes.
void console(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

//! stdout unbuffered (Vita3K's log and a Vita's console show it as it's written) and a report of
//! uncaught exceptions before abort.
void init_console();

//! A thread that logs a heartbeat (clocks, heap use) to boot.log every 5 seconds.
void start_watchdog();

//! The runtime's command line. A Vita app gets none, so it's read from <data_dir>/args.txt
//! (arguments separated by spaces or newlines, as after "gk" on a desktop), and without that
//! file Jak 1 boots on the screen (with --no-display too in a build without the renderer), with
//! settings in <data>/config and saves on a PS2 folder memory card in <data>/memcards/Mcd001.ps2:
//!   --disable-ansi -g jak1 --proj-path <data> --config-path <data>/config
//!   --memcard-path <data>/memcards/Mcd001.ps2 -- -boot -fakeiso
//! An args.txt that starts with "+" adds the rest to those runtime arguments (before "--").
//! It also sets the environment variables of <data_dir>/env.txt (KEY=VALUE lines), which a Vita
//! has no other way to set: the desktop tools' (OG_FRAME_CAPTURE_FRAMES, OG_SCREENSHOT_DIR) and
//! the switches of game/goal2c/goal2c_jak1.h (GOAL2C_FINGERPRINT...).
std::vector<char*> runtime_args(int argc, char** argv);

}  // namespace vita
