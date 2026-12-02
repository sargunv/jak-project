#pragma once

/*!
 * @file vita_platform.h
 * What the runtime needs from the PS Vita that the other platforms get from POSIX: memory, the
 * memory card's paths and logging. Only built for the Vita (docs/vita/README.md).
 */

#include <cstddef>
#include <string>
#include <vector>

#include "common/common_types.h"

// Jak 1's main memory beside GOAL memory's 64 MB (vita_platform.cpp): newlib's heap, the level
// heap (the renderer's loader's data, so that levels coming and going don't fragment newlib's
// heap) and vitaGL's main memory pool past its first 8 MB (vita_display.cpp). The level heap's peak
// over every level is 47-49 MB. vitaGL's 40 MB more take the levels' GPU buffers that don't fit in
// video memory, which in newlib's heap (38 MB of it in a long run) came and went among small
// long-lived blocks until no piece of 1 MB was left; they fit in the pool since the trees go up in
// pieces of 4 MB (LoaderStages.cpp). Before that the pool didn't take village3's 18 MB tie buffer.
// On a Vita the app's own code (22 MB for Jak 1) and the system modules it loads come out of the
// same budget, about 28 MB that Vita3K doesn't count: 280 MB left GOAL memory 27 MB short on a Vita
// Slim. 22 MB of vitaGL's extra moved to its physically contiguous pool (vita_display.cpp), which is
// apart from main memory, and newlib's heap is 16 MB smaller (168 MB).
#define OG_VITA_JAK1_MAIN_MB 242
#define OG_VITA_LEVEL_HEAP_MB 56
#define OG_VITA_JAK1_GL_EXTRA_MB 18
// Jak 2's and 3's: newlib's heap and the level heap share OG_VITA_JAK2_MAIN_MB, and vitaGL's main memory
// pool has 72 MB (vita_display.cpp).
#define OG_VITA_JAK2_MAIN_MB 216
#define OG_VITA_JAK2_LEVEL_HEAP_MB 60

namespace vita {

//! Where the game's data and the runtime's files live: ux0:data/opengoal (a Vita data bundle,
//! built on a desktop with `mise run vita:data`).
const char* data_dir();

//! GOAL memory: one block of main memory (sceKernelAllocMemBlock), zeroed by the caller.
u8* alloc_goal_memory(size_t size);
//! Lets the calling thread make system calls from stacks in [base, base + size) too (on a Vita a
//! system call from outside the thread's stack bounds kills the app; GOAL code's stacks are in GOAL
//! memory). alloc_goal_memory does it for GOAL memory.
void allow_stack_range(const void* base, size_t size);
void free_goal_memory(u8* mem);

//! Free main memory now, in bytes, for the log.
size_t free_main_memory();

//! The largest block newlib's heap could allocate now (to 64 KB), for the log: its free memory
//! can be in pieces.
size_t largest_free_block();

//! Allocations on the calling thread (the renderer's loader) come from the level heap, a block of
//! their own, while it has room (vita_platform.cpp).
void use_level_heap();
//! While one is alive, the calling thread's allocations also come from the level heap: the
//! renderer's thread while it sets up a level's draws (index lists and the like, which live as
//! long as the level). One thread at a time (the renderer's).
struct LevelAllocations {
  LevelAllocations();
  ~LevelAllocations();
  LevelAllocations(const LevelAllocations&) = delete;
  LevelAllocations& operator=(const LevelAllocations&) = delete;
};
//! The level heap's use, for the heartbeat ("" without one).
std::string level_heap_stats();

//! With OG_VITA_HEAP_MAP set, a map of newlib's heap in boot.log: free blocks by size, and the
//! callers of the blocks in use (vita_platform.cpp).
void log_heap_map(const char* when);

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
