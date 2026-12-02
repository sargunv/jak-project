/*!
 * @file vita_display.cpp
 * vitaGL for the renderer on the PS Vita (vita_display.h).
 */

#include "vita_display.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <malloc.h>
#include <string>
#include <vitaGL.h>

#include "common/common_types.h"
#include "common/log/log.h"

#include "game/graphics/gl.h"
#include "game/vita/vita_perf.h"
#include "game/vita/vita_platform.h"
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include "fmt/format.h"

namespace vita {

namespace {
constexpr int MB = 1024 * 1024;
// vitaGL's pools. Textures, vertex and index buffers and render targets come from them, video
// memory (CDRAM) first, then main memory, and when they're full newlib's heap. Main memory is
// shared with GOAL memory and newlib's heap (vita_platform.cpp). A big tree's buffer once found no
// piece of the main memory pool that big and went to the heap anyway; with vglUseExtraMem(GL_FALSE)
// Vita3K crashed host side while the second level loaded (docs/vita/ROADMAP.md).
constexpr int kLegacyPool = 2 * MB;  // vitaGL's immediate mode, which the renderer doesn't use
// Its main memory pool holds 3 MB or less with every level we've drawn (the "[vita] memory" log
// lines): what doesn't fit in video memory goes to newlib's heap, which the 16 MB taken from this
// pool went to (vita_platform.cpp).
// Jak 2 and 3 have 64 MB more, taken from newlib's heap (vita_platform.cpp): its levels' textures and
// buffers overflow video memory, and in newlib's heap they fragmented it. Jak 1 has
// OG_VITA_JAK1_GL_EXTRA_MB more (vita_platform.h) for the same reason, now that its trees go to
// the GPU in pieces of 4 MB (an 18 MB tie buffer found no room in a bigger pool either).
#ifndef OG_VITA_GAME
#define OG_VITA_GAME "jak1"
#endif
constexpr int kRamPool = (OG_VITA_GAME[3] != '1' ? 72 : 8 + OG_VITA_JAK1_GL_EXTRA_MB) * MB;
// vitaGL's pool for per-frame data (client arrays and indices), split over the display buffers.
// Its default, 32 MB, spilled two thirds into video memory, where the levels' buffers belong.
constexpr int kCircularPool = 15 * MB;
// Of the 112 MB of video memory Vita3K gives the app; a 100 MB pool leaves vitaGL too little to
// start (its display buffers and sce_gxm's are outside the pool).
constexpr int kCdramPool = 96 * MB;
// Physically contiguous memory is apart from main memory: the Vita (and Vita3K) leave an app 26
// MB of it. vitaGL places GPU data there after video memory and its main memory pool, before
// newlib's heap: Jak 3's rail levels hold 94 MB of vertex buffers, and their overflow into
// newlib's heap (51 MB) ran it out. Jak 1 has 24 MB too, in place of 22 MB of its main memory pool
// (vita_platform.h); Jak 2 keeps the 2 MB it was checked with.
constexpr int kPhycontPool = (OG_VITA_GAME[3] == '2' ? 2 : 24) * MB;
constexpr int kCommonDialogPool = 1 * MB;
}  // namespace

bool init_gl() {
  SceKernelFreeMemorySizeInfo info{};
  info.size = sizeof(info);
  sceKernelGetFreeMemorySize(&info);
  const int cdram_pool = kCdramPool;
  lg::info(
      "[vita] vitaGL: {} MB of main memory, {} MB of video memory, {} MB of physically "
      "contiguous memory free before its pools; video memory pool {} MB",
      free_main_memory() / MB, info.size_cdram / MB, info.size_phycont / MB, cdram_pool / MB);
  // compiled shaders (vita/vitagl.cmake). The default path has the title ID, which vitaGL reads
  // without a terminating zero (Vita3K once crashed on the garbage after it).
  vglSetShaderCachePath("ux0:data/opengoal/shader-cache");
  vglSetCircularPoolSize(kCircularPool);
  // each frame the display queue hands to the display, for the [perf] line's "shown"
  vglSetDisplayCallback([](void*) { vita_perf::frame_shown(); });
  if (vglInitWithCustomSizes(kLegacyPool, kScreenWidth, kScreenHeight, kRamPool, cdram_pool,
                             kPhycontPool, kCommonDialogPool, SCE_GXM_MULTISAMPLE_NONE)) {
    lg::warn("[vita] vitaGL lowered the resolution below {}x{}", kScreenWidth, kScreenHeight);
  }
  set_frame_pacing(true, 60);
  // where the pools are, to read addresses in crash logs
  for (auto [type, name] : {std::pair{VGL_MEM_VRAM, "video"}, std::pair{VGL_MEM_RAM, "main"},
                            std::pair{VGL_MEM_PHYCONT, "phycont"}}) {
    void* probe = vglAlloc(64, type);
    lg::info("[vita] vitaGL {} memory pool near {}", name, probe);
    vglFree(probe);
  }
  lg::info("[vita] vitaGL: {}", (const char*)glGetString(GL_VERSION));
  log_gl_memory("vitaGL started");
  return true;
}

namespace {
std::string g_hold_marker;
}

void hold_next_frame(const char* marker) {
  g_hold_marker = marker;
}

}  // namespace vita

// vitaGL's ring for each frame's temporary data (client indices, draws' uniforms), one per display
// buffer: what spills past it is allocated from its pools and freed frames later
extern "C" uint8_t* circular_data_pool[];
extern "C" uint8_t* circular_data_pool_ptr[];
extern "C" uint8_t* circular_data_pool_limit[];
extern "C" int vgl_circular_idx;

namespace vita {
namespace {
size_t g_ring_peak = 0;     // the most a frame put in it since the last memory line
u32 g_ring_overruns = 0;    // frames that spilled past it since then
size_t g_ring_spilled = 0;  // and the most one spilled
}  // namespace

void swap_buffers() {
  {
    const int i = vgl_circular_idx;
    const size_t used = circular_data_pool_ptr[i] - circular_data_pool[i];
    const size_t cap = circular_data_pool_limit[i] - circular_data_pool[i];
    g_ring_peak = std::max(g_ring_peak, used);
    if (used > cap) {
      g_ring_overruns++;
      g_ring_spilled = std::max(g_ring_spilled, used - cap);
    }
  }
  // OpenGL errors of the frame (vitaGL keeps the first one until it's read)
  static u64 frame = 0;
  static int logged = 0;
  frame++;
  GLenum error = glGetError();
  if (error != GL_NO_ERROR && logged < 20) {
    logged++;
    lg::error("[vita] OpenGL error 0x{:x} in frame {}", (unsigned)error, frame);
  }
  vglSwapBuffers(GL_FALSE);
  vita_perf::frame_submitted();
  og_vita_draw_check_frame(frame);
  og_vita_gl_copy_stats_frame(frame);
  og_vita_upload_frame_end();
  if (!g_hold_marker.empty()) {
    const char* env = std::getenv("OG_VITA_FRAME_HOLD");
    const int seconds = env ? std::atoi(env) : 0;
    if (seconds > 0) {
      glFinish();
      if (FILE* f = fopen(g_hold_marker.c_str(), "w")) {
        fputs("shown\n", f);
        fclose(f);
      }
      lg::info("[vita] frame {} held on the screen for {} s", frame, seconds);
      sceKernelDelayThread(seconds * 1000000);
    }
    g_hold_marker.clear();
  }
  if (frame == 1 || frame % 1800 == 0) {
    log_gl_memory(frame == 1 ? "first frame" : "every 1800 frames");
  }
}

void set_frame_pacing(bool vsync, int target_fps) {
  static int last = -1;
  int interval = 0;
  if (vsync) {
    interval = target_fps > 0 ? (60 + target_fps / 2) / target_fps : 1;
    interval = interval < 1 ? 1 : interval > 4 ? 4 : interval;
  }
  if (interval != last) {
    last = interval;
    // vitaGL's display queue waits for this many vertical blanks after each frame
    eglSwapInterval(0, interval);
    lg::info("[vita] frame pacing: {} (target {} fps)",
             interval ? fmt::format("every {} vertical blanks", interval) : "no vsync", target_fps);
  }
}

namespace {
/*!
 * What each of vitaGL's pools can still give: in 1 MB pieces, and its largest piece (to 64 KB),
 * each allocated and freed again. vglMemFree's statistics are garbage in Vita3K.
 */
std::string probe_pools() {
  static void* pieces[256];
  std::string out;
  const std::pair<vglMemType, const char*> pools[] = {
      {VGL_MEM_VRAM, "video memory"}, {VGL_MEM_RAM, "main memory"}, {VGL_MEM_PHYCONT, "phycont"}};
  for (auto& [type, name] : pools) {
    size_t lo = 0, hi = 128 * MB;
    while (hi - lo > 64 * 1024) {
      const size_t mid = ((lo + hi) / 2) & ~(size_t)(64 * 1024 - 1);
      if (void* a = vglAlloc(mid, type)) {
        vglFree(a);
        lo = mid;
      } else {
        hi = mid;
      }
    }
    int n = 0;
    while (n < 256 && (pieces[n] = vglAlloc(MB, type))) {
      n++;
    }
    for (int i = 0; i < n; i++) {
      vglFree(pieces[i]);
    }
    out += fmt::format("{}{} {} MB (largest {:.1f})", out.empty() ? "" : ", ", name, n,
                       lo / (double)MB);
  }
  return out;
}
}  // namespace

void log_gl_memory(const char* when, bool probe) {
  struct mallinfo mi = mallinfo();
  // vglMemFree isn't here: its pools' statistics are garbage in Vita3K. These are what the
  // renderer handed vitaGL.
  size_t static_buffers, stream_buffers, textures, video, heap, pools, tex_video, tex_heap,
      tex_pools;
  og_vita_gl_memory(&static_buffers, &stream_buffers, &textures);
  og_vita_gl_buffer_places(&video, &heap, &pools);
  og_vita_gl_texture_places(&tex_video, &tex_heap, &tex_pools);
  lg::info(
      "[vita] memory ({}): heap used {} MB of {} MB (largest free block {} MB); main memory free "
      "{} MB; vitaGL holds {} MB static buffers, {} MB stream buffers ({} MB in video memory, {} "
      "MB in the heap, {} MB in its pools), {} MB textures (first levels; with their mipmaps "
      "{} MB in video memory, {} MB in the heap, {} MB in its pools)",
      when, (unsigned)(mi.uordblks / MB), (unsigned)(mi.arena / MB), largest_free_block() / MB,
      free_main_memory() / MB, static_buffers / MB, stream_buffers / MB, video / MB, heap / MB,
      pools / MB, textures / MB, tex_video / MB, tex_heap / MB, tex_pools / MB);
  lg::info(
      "[vita] vitaGL's frame data ring: at most {:.1f} of {:.1f} MB a frame since the last line, "
      "{} frames past it (by up to {:.1f} MB)",
      g_ring_peak / (double)MB,
      (circular_data_pool_limit[0] - circular_data_pool[0]) / (double)MB, g_ring_overruns,
      g_ring_spilled / (double)MB);
  g_ring_peak = 0;
  g_ring_overruns = 0;
  g_ring_spilled = 0;
  if (probe) {
    lg::info("[vita] vitaGL's pools can still give: {}", probe_pools());
  }
  if (std::string(when) == "first frame") {
    lg::info("[vita] stream buffers by renderer: {}", og_vita_stream_buffers_by_renderer());
  }
  std::string top;
  const uint64_t uploads = og_vita_take_upload_peak(&top);
  lg::info("[vita] the renderers' buffer uploads: at most {:.1f} MB in a frame since the last line "
           "({})",
           uploads / (double)MB, top);
}

}  // namespace vita

// vita/patches/vitagl-alloc-failures.patch: an allocation vitaGL couldn't make. Stage 0: the first
// try failed, and vitaGL now waits for the GPU and collects garbage (up to a second each time);
// stage 1: it gave up, and the buffer or texture is left without data.
namespace {
std::atomic<unsigned> g_vitagl_gave_up{0};
}  // namespace

//! Allocations vitaGL gave up on so far (the loader checks its big buffers with it).
extern "C" unsigned og_vitagl_failed_allocations() {
  return g_vitagl_gave_up.load();
}

extern "C" void og_vitagl_alloc_failed(size_t size, int for_gpu, int stage) {
  if (stage) {
    g_vitagl_gave_up++;
  }
  static int logged = 0;
  if (logged >= 40) {
    return;
  }
  logged++;
  struct mallinfo mi = mallinfo();
  size_t largest = vita::largest_free_block();
  lg::error(
      "[vita] vitaGL couldn't allocate {} KB {} ({}); heap used {} MB of {} MB (largest free "
      "block {} KB), main memory free {} MB",
      (unsigned)(size / 1024), for_gpu ? "for the GPU" : "for the CPU",
      stage ? "gave up" : "collecting garbage", (unsigned)(mi.uordblks / (1024 * 1024)),
      (unsigned)(mi.arena / (1024 * 1024)), (unsigned)(largest / 1024),
      vita::free_main_memory() / (1024 * 1024));
  if (stage || logged <= 2) {
    vita::log_gl_memory("failed allocation", false);
  }
}

// vitaGL copies with sceClibMemcpy and sceDmacMemcpy (vgl_fast_memcpy, vgl_memcpy). A copy to or
// from near address 0 (an allocation that failed and wasn't checked) faults host side in Vita3K,
// with no word on who made it. The link wraps both (game/CMakeLists.txt): such a copy is skipped
// and logged with its caller, as an offset from og_vitagl_alloc_failed, which
// arm-vita-eabi-addr2line maps in game/gk.
namespace {
void null_copy(const char* fn, void* caller, const void* dst, const void* src, unsigned size) {
  static int logged = 0;
  if (logged < 20) {
    logged++;
    lg::error(
        "[vita] {} near address 0 skipped: {} bytes from {} to {}, called from "
        "og_vitagl_alloc_failed{:+#x}",
        fn, size, src, dst, (intptr_t)caller - (intptr_t)(void*)&og_vitagl_alloc_failed);
  }
}
//! An address in the first 16 MB, where nothing is mapped: a null pointer plus an offset.
bool near_null(const void* p) {
  return (uintptr_t)p < 0x1000000;
}
}  // namespace

extern "C" {
void* __real_sceClibMemcpy(void* dst, const void* src, SceSize len);
void* __real_sceDmacMemcpy(void* dst, const void* src, SceSize len);
void* __wrap_sceClibMemcpy(void* dst, const void* src, SceSize len) {
  if ((near_null(dst) || near_null(src)) && len) {
    null_copy("sceClibMemcpy", __builtin_return_address(0), dst, src, len);
    return dst;
  }
  return __real_sceClibMemcpy(dst, src, len);
}
void* __wrap_sceDmacMemcpy(void* dst, const void* src, SceSize len) {
  if ((near_null(dst) || near_null(src)) && len) {
    null_copy("sceDmacMemcpy", __builtin_return_address(0), dst, src, len);
    return dst;
  }
  return __real_sceDmacMemcpy(dst, src, len);
}
}

#ifdef OG_VITA_GL_TRACE
// vitagl_compat.h's trace of what hands vitaGL memory
void og_vita_gl_trace(const char* fmt, ...) {
  char buf[512];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  lg::info("gl: {}", buf);
}
#endif
