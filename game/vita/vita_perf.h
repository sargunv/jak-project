#pragma once

/*!
 * @file vita_perf.h
 * Per-frame CPU timing on the PS Vita, so a run on hardware says where the time goes. Each
 * thread adds what it spends to a slot; every OG_VITA_PERF game frames (default 300, 0 for
 * off) the game thread logs one line:
 *
 *   [perf] 300 frames, 10.01 s, 30.0 fps | goal 21.4 ms/frame (max 34.0) | wait 11.9 |
 *   render 17.2 ms/frame (max 24.1, 300 frames) | swap 2.0 | audio 1.1 ms per 10.7 ms buffer
 *   (10% of a core)
 *
 * - goal: the game thread's time between waits for the display (GOAL code and the C kernel it
 *   calls, DMA included), per game frame. wait: its time waiting for vsync and the renderer.
 * - render: the render thread's render_game_frame, per drawn frame; swap: vitaGL's swap.
 * - audio: the 989snd mixer's Tick per buffer of 512 samples, and its share of the third core.
 * - shown: frames the display queue handed to the display (the GPU finished them), per second:
 *   what the screen shows, where fps counts game frames. submit to shown: from vglSwapBuffers to
 *   that frame's display callback, per frame (the GPU's work on it and the queue ahead of it).
 *
 * Times are sceKernelGetProcessTimeWide's (microseconds). In Vita3K they're the emulator's, not
 * hardware's.
 */

#include "common/common_types.h"

namespace vita_perf {

enum Slot { GOAL, WAIT, RENDER, SWAP, AUDIO, kSlots };

u64 now_us();
void add(Slot slot, u64 us);

//! The game thread: entering and leaving a wait for the display (vsync, sync_path).
void wait_begin();
void wait_end();
//! The game thread, once per game frame (vsync): logs every OG_VITA_PERF frames.
void game_frame();
//! The render thread, once per drawn frame.
void drawn_frame();
//! The render thread, after handing a frame to vitaGL's display queue (vglSwapBuffers).
void frame_submitted();
//! vitaGL's display queue callback: the GPU finished a frame and it's handed to the display.
void frame_shown();

//! Adds the scope's time to a slot.
class Scope {
 public:
  explicit Scope(Slot slot) : m_slot(slot), m_t0(now_us()) {}
  ~Scope() { add(m_slot, now_us() - m_t0); }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  Slot m_slot;
  u64 m_t0;
};

}  // namespace vita_perf
