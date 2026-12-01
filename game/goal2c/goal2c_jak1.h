#pragma once

/*!
 * @file goal2c_jak1.h
 * goal2c mixed mode for Jak 1, 2 and 3 in the desktop runtime, and the deterministic runs that
 * check it (the file kept its name from when it was Jak 1's only).
 * From jak-vita (https://github.com/Diegoio68/jak-vita, ISC), by Diego and contributors; ported
 * to arm64 in this fork.
 *
 * Everything here is off unless an environment variable turns it on:
 *
 * - GOAL2C_LIB=<library>: a library built by goalc/c_backend/tools/build_pc_lib.py. After an
 *   object is linked and its top level has run, its functions and methods are replaced with
 *   their C translation from the library. The rest of the game stays in goalc's code; calls
 *   between the two go through trampolines. An object whose segments differ from the one that
 *   was translated stays in goalc's code.
 * - GOAL2C_FINGERPRINT=1: deterministic mode (virtual clock, synchronous IOP loads, sound info
 *   computed on the EE) and a hash of each frame's DMA chain in the log:
 *   "[fingerprint] <frame> <hash> strict <hash> ...". Two runs that compute the same frames
 *   log the same hashes.
 * - GOAL2C_JUMP=<continue point> (with GOAL2C_FINGERPRINT): GOAL2C_JUMP_FRAME frames (600) after
 *   *target* exists, start play there, as the REPL's (start 'play (get-continue-by-name ...)).
 * - GOAL2C_REPLAY=<script> / GOAL2C_RECORD=<file>: pad 0 from a script, or recorded to one.
 * - GOAL2C_STATE=1 (with GOAL2C_FINGERPRINT): "[state] <frame> <hash>", a hash of the game state
 *   (process tree, camera, game-info), and GOAL2C_STATE_DETAIL=<frame>,... to see what differs.
 * - GOAL2C_OBJ_GOAL=<obj>,... (or all) / GOAL2C_FN_GOAL=<name>,...: keep those in goalc's code.
 * - GOAL2C_SCRUB_STACK=1: with the native suspend, in deterministic mode, zero the dead part of
 *   the process stack on each resume (Jak 3: also when a thread starts, after each C++ or mips2c
 *   function GOAL calls, and a mips2c function's stack before it runs). GOAL2C_SCRUB_BYTE=<n>
 *   fills with n instead, to find code that reads dead stack.
 * - Jak 3's deterministic RpcBusy (game/kernel/common/kdgo.cpp): GOAL2C_RPC_WAIT_MS (2000) bounds
 *   its wait, GOAL2C_RPC_LOG=1 logs each answer.
 * - GOAL2C_FLUSH_DENORMALS=1 (deterministic mode): float math on the EE thread flushes denormals
 *   to zero, as on the Vita, so a desktop run can be compared with one there.
 * - GOAL2C_MEM_DUMP=<frame>:<start>:<size> (hex, with GOAL2C_FINGERPRINT): GOAL memory at that
 *   frame to a file, to see where two machines' heaps differ. GOAL2C_MEM_DUMP_SYMS=<name>,...
 *   logs those symbols' values at that frame, to tell what's where in the dump.
 * - GOAL2C_NATIVE_KERNEL=1 (with GOAL2C_LIB): the kernel's asm functions in C++ (thread switches,
 *   catch and throw), and the translated deactivate, enter-state and compute-alignment!, whose
 *   jumps need them. See install_native_kernel in goal2c_jak1.cpp.
 *
 * Mixed mode exists on arm64 (macOS and Linux). jak-vita's x86-64 Linux trampolines aren't
 * ported yet; there GOAL2C_LIB is ignored with a warning.
 */

#include "common/versions/versions.h"

struct ObjectFileHeader;

namespace goal2c_runtime {

//! The games the switches work in: Jak 1, and Jak 2 and Jak 3 (mixed mode, deterministic runs,
//! level jumps and pad scripts; not GOAL2C_PROGRESS or the deterministic sound info yet).
inline bool game_supported(GameVersion v) {
  return v == GameVersion::Jak1 || v == GameVersion::Jak2 || v == GameVersion::Jak3;
}

//! Call right after running the top level of a v3 object (Jak 1 or Jak 2).
void after_link_jak1(const char* object_name, ObjectFileHeader* ofh);

//! Functions of that object replaced with C in its last link (for tests).
int replaced_functions(const char* object_name);

//! With GOAL2C_FINGERPRINT, hashes the DMA chain the game sends to the renderer and logs it.
//! Called from send_gfx_dma_chain. The chain holds the geometry, camera matrices, colors... of
//! everything drawn: if anything computes differently, it changes.
void frame_fingerprint(unsigned int chain);

//! With GOAL2C_FINGERPRINT and no display, once the chain is sent: zeroes the frame's DMA
//! buffers, so bytes the game leaves unwritten in them are the same in every run.
void after_dma_chain(unsigned int chain);

//! In deterministic mode, a virtual clock for __read-ee-timer (300 MHz): exactly 1/60 s per
//! frame, and a little on each read. Returns false when deterministic mode is off.
bool virtual_ee_timer(unsigned long long* ticks);

//! GOAL2C_REPLAY / GOAL2C_RECORD: replaces (or records) pad 0's data for this frame. Script
//! frames count from when *target* exists, so every run gets the same input on the same frame.
void scripted_pad(unsigned long long cpad_info);

//! Deterministic mode (GOAL2C_FINGERPRINT or GOAL2C_RECORD): virtual 1/60 s clock per frame,
//! and IOP loads that finish in the frame they're checked.
bool deterministic_mode();

//! Jak 3's deterministic runs with GOAL2C_SCRUB_STACK (desktop arm64): a C++ function GOAL calls,
//! or a mips2c function, wrapped so that what it left on GOAL's shared stacks is zeroed when it
//! returns (otherwise the function itself).
void* deterministic_c_fn(void* fn);
unsigned long long (*deterministic_mips2c(unsigned long long (*exec)(void*),
                                          unsigned int stack_size))(void*);

//! GOAL2C_JUMP: called by the kernel before each dispatch.
void before_kernel_dispatch();

//! Deterministic sound (det_sound_jak1.cpp): in deterministic mode *sound-iop-info* (strpos...)
//! is computed on the EE from the game's stream commands (RPC channel 5), not by the IOP.
bool det_sound_on();
void det_play_rpc(const void* send, int size);
void det_sound_frame();
void det_sound_reset();

}  // namespace goal2c_runtime
