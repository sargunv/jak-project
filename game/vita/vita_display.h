#pragma once

/*!
 * @file vita_display.h
 * The PS Vita's screen for the renderer: vitaGL's setup, its memory pools, and buffer swaps.
 * game/graphics/pipelines/opengl.cpp calls these on __vita__ instead of SDL's OpenGL context.
 */

#include <cstddef>

namespace vita {

constexpr int kScreenWidth = 960;
constexpr int kScreenHeight = 544;

//! Starts vitaGL on the calling thread (the main thread, which draws). False if it failed.
bool init_gl();

//! Shows the frame drawn since the last swap.
void swap_buffers();

//! After the next swap, keeps that frame on the screen for OG_VITA_FRAME_HOLD seconds (env), having
//! written "shown" to marker, so a screenshot of Vita3K's window shows it (vita/scripts/
//! vita-frame.py: Vita3K on macOS can't copy a frame back for glReadPixels).
void hold_next_frame(const char* marker);

//! Frame pacing: with vsync, a swap waits for the 60 Hz screen's vertical blank, every
//! 60 / target_fps of them (2 at 30 fps), so the frame rate is steady without a CPU timer. Without
//! vsync, swaps don't wait.
void set_frame_pacing(bool vsync, int target_fps);

//! Logs what vitaGL's memory pools and the newlib heap have left. With probe (on the render
//! thread, outside vitaGL), it also tries how much each of vitaGL's pools can still give.
void log_gl_memory(const char* when, bool probe = true);

}  // namespace vita
