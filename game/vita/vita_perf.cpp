/*!
 * @file vita_perf.cpp
 * Per-frame CPU timing on the PS Vita (vita_perf.h).
 */

#include "vita_perf.h"

#include <atomic>
#include <cstdlib>

#include "common/log/log.h"

#include <psp2/kernel/processmgr.h>

namespace vita_perf {

namespace {
struct Counter {
  std::atomic<u64> sum{0};
  std::atomic<u64> max{0};
  std::atomic<u32> count{0};
};
Counter g_slots[kSlots];
std::atomic<u32> g_drawn{0};

// the game thread's
u64 g_busy_since = 0;
u64 g_wait_since = 0;
u64 g_window_start = 0;
u64 g_frame_busy = 0;  // busy time in the current game frame
u32 g_frames = 0;

int interval() {
  static const int frames = [] {
    const char* e = std::getenv("OG_VITA_PERF");
    return e && *e ? std::atoi(e) : 300;
  }();
  return frames;
}

void bump_max(std::atomic<u64>& m, u64 v) {
  u64 cur = m.load(std::memory_order_relaxed);
  while (v > cur && !m.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {
  }
}

struct Taken {
  u64 sum, max;
  u32 count;
};
Taken take(Slot s) {
  auto& c = g_slots[s];
  return {c.sum.exchange(0), c.max.exchange(0), c.count.exchange(0)};
}
}  // namespace

u64 now_us() {
  return sceKernelGetProcessTimeWide();
}

void add(Slot slot, u64 us) {
  auto& c = g_slots[slot];
  c.sum.fetch_add(us, std::memory_order_relaxed);
  c.count.fetch_add(1, std::memory_order_relaxed);
  bump_max(c.max, us);
}

void wait_begin() {
  u64 t = now_us();
  if (g_busy_since) {
    g_frame_busy += t - g_busy_since;
  }
  g_wait_since = t;
}

void wait_end() {
  u64 t = now_us();
  if (g_wait_since) {
    add(WAIT, t - g_wait_since);
    g_wait_since = 0;
  }
  g_busy_since = t;
}

void drawn_frame() {
  g_drawn.fetch_add(1, std::memory_order_relaxed);
}

namespace {
// submit times of frames in vitaGL's display queue, oldest first: the render thread adds, the
// display queue's callback takes (one each)
constexpr u32 kQueue = 16;
u64 g_submitted_at[kQueue];
std::atomic<u32> g_submit_head{0}, g_submit_tail{0};
std::atomic<u32> g_shown{0};
Counter g_latency;
}  // namespace

void frame_submitted() {
  const u32 h = g_submit_head.load(std::memory_order_relaxed);
  if (h - g_submit_tail.load(std::memory_order_acquire) < kQueue) {
    g_submitted_at[h % kQueue] = now_us();
    g_submit_head.store(h + 1, std::memory_order_release);
  }
}

void frame_shown() {
  g_shown.fetch_add(1, std::memory_order_relaxed);
  const u32 t = g_submit_tail.load(std::memory_order_relaxed);
  if (t != g_submit_head.load(std::memory_order_acquire)) {
    const u64 us = now_us() - g_submitted_at[t % kQueue];
    g_latency.sum.fetch_add(us, std::memory_order_relaxed);
    g_latency.count.fetch_add(1, std::memory_order_relaxed);
    bump_max(g_latency.max, us);
    g_submit_tail.store(t + 1, std::memory_order_release);
  }
}

void game_frame() {
  const int n = interval();
  if (n <= 0) {
    return;
  }
  // the busy time up to here belongs to the frame that ends (vsync is called after wait_begin)
  add(GOAL, g_frame_busy);
  g_frame_busy = 0;
  u64 t = now_us();
  if (!g_window_start) {
    g_window_start = t;
    take(GOAL);
    take(WAIT);
    return;
  }
  if (++g_frames < (u32)n) {
    return;
  }
  double secs = (t - g_window_start) / 1e6;
  auto goal = take(GOAL), wait = take(WAIT), render = take(RENDER), swap = take(SWAP),
       audio = take(AUDIO);
  u32 drawn = g_drawn.exchange(0);
  const u32 shown = g_shown.exchange(0);
  const u64 lat_sum = g_latency.sum.exchange(0), lat_max = g_latency.max.exchange(0);
  const u32 lat_n = g_latency.count.exchange(0);
  auto per = [](const Taken& x, u32 frames) { return frames ? x.sum / 1000.0 / frames : 0.0; };
  // the mixer's buffers are 512 samples at 48 kHz: 10.67 ms
  double audio_share = secs > 0 ? audio.sum / 1e6 / secs * 100 : 0;
  lg::info(
      "[perf] {} frames, {:.2f} s, {:.1f} fps | goal {:.1f} ms/frame (max {:.1f}) | wait {:.1f} | "
      "render {:.1f} ms/frame (max {:.1f}, {} frames) | swap {:.1f} | audio {:.2f} ms per 10.7 "
      "ms buffer ({:.0f}% of a core) | shown {:.1f} fps ({} frames), submit to shown {:.1f} ms "
      "(max {:.1f})",
      g_frames, secs, secs > 0 ? g_frames / secs : 0, per(goal, g_frames), goal.max / 1000.0,
      per(wait, g_frames), per(render, drawn), render.max / 1000.0, drawn, per(swap, drawn),
      audio.count ? audio.sum / 1000.0 / audio.count : 0.0, audio_share,
      secs > 0 ? shown / secs : 0, shown, lat_n ? lat_sum / 1000.0 / lat_n : 0.0,
      lat_max / 1000.0);
  g_frames = 0;
  g_window_start = t;
}

}  // namespace vita_perf
