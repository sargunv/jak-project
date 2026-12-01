// replay: draws a frame capture (game/graphics/opengl_renderer/FrameCapture.h) with the renderer on
// vitaGL, the Vita's side of render-replay. It needs no GOAL code, so the renderer can be checked
// on the Vita before the game runs there.
//
// Reads ux0:data/opengoal/replay/capture.fcap and the levels it names from
// ux0:data/opengoal/out/<the capture's game>/fr3/ (vita:replay copies both from the desktop:
// docs/vita/README.md). The shaders are in the VPK. Draws the capture for kRunSeconds, presenting
// each frame, then exits; vita:run takes the screenshot. Logs to ux0:data/opengoal/replay.log.

#include <cstdint>
#include <exception>
#include <malloc.h>
#include <memory>
#include <string>
#include <vector>
#include <vitaGL.h>

#include "common/custom_data/Tfrag3Data.h"
#include "common/goal_constants.h"
#include "common/log/log.h"
#include "common/util/FileUtil.h"
#include "common/util/compress.h"

#include "../common/log.h"
#include "game/graphics/opengl_renderer/FrameReplay.h"
#include "game/graphics/opengl_renderer/OpenGLRenderer.h"
#include "game/graphics/texture/TexturePool.h"
#include <psp2/ctrl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>

using vita_log::log;

// The newlib heap: what the renderer, the loader's level data and the capture get
// (VitaSDK reads this symbol).
unsigned int _newlib_heap_size_user = 276 * 1024 * 1024;

extern GameVersion g_game_version;  // stubs.cpp

namespace {

constexpr int kWidth = 960;
constexpr int kHeight = 544;
constexpr int kRunSeconds = 20;
constexpr uint32_t kShotFrame = 30;
constexpr const char* kData = "ux0:data/opengoal";

unsigned heap_mb() {
  return (unsigned)(mallinfo().uordblks / (1024 * 1024));
}

std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string line = text.substr(start, end - start);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
      line.pop_back();
    }
    lines.push_back(line);
    start = end + 1;
  }
  return lines;
}

// the capture's game's fr3 files, as the desktop's out/<game>/fr3
std::string fr3_dir(GameVersion game) {
  return std::string(kData) + "/out/" + game_version_names[game] + "/fr3";
}

int level_count(GameVersion game) {
  switch (game) {
    case GameVersion::Jak1:
      return jak1::LEVEL_TOTAL;
    case GameVersion::Jak2:
      return jak2::LEVEL_TOTAL;
    case GameVersion::Jak3:
      return jak3::LEVEL_TOTAL;
    default:
      return jakx::LEVEL_TOTAL;
  }
}

bool file_exists(const char* path) {
  SceIoStat st;
  return sceIoGetstat(path, &st) >= 0;
}

// Reads the capture's levels as the loader does, without OpenGL: checks the data on the Vita's
// 32-bit CPU where shaders can't compile (no libshacccg.suprx), and stops there.
int check_levels(const FrameReplay& replay, GameVersion game) {
  std::vector<std::string> names = {"GAME"};
  auto levels = replay.levels();
  names.insert(names.end(), levels.begin(), levels.end());
  for (auto& name : names) {
    const std::string path = fr3_dir(game) + "/" + name + ".fr3";
    auto data = file_util::read_binary_file(path);
    auto decompressed = compression::decompress_zstd(data.data(), data.size());
    Serializer ser(decompressed.data(), decompressed.size());
    tfrag3::Level level;
    level.serialize(ser);
    size_t tfrags = 0, ties = 0;
    for (auto& trees : level.tfrag_trees) {
      tfrags += trees.size();
    }
    for (auto& trees : level.tie_trees) {
      ties += trees.size();
    }
    log("replay: %s.fr3: %u bytes, %u textures, %u tfrag trees, %u tie trees, %u shrub trees, "
        "%u merc models",
        name.c_str(), (unsigned)decompressed.size(), (unsigned)level.textures.size(),
        (unsigned)tfrags, (unsigned)ties, (unsigned)level.shrub_trees.size(),
        (unsigned)level.merc_data.models.size());
  }
  return 0;
}

int run(bool can_compile) {
  const std::string capture_path = std::string(kData) + "/replay/capture.fcap";
  log("replay: reading %s", capture_path.c_str());
  FrameCapture capture;
  log("replay: %u bytes compressed", (unsigned)file_util::read_binary_file(capture_path).size());
  if (!read_frame_capture(capture_path, &capture)) {
    log("replay: no capture at %s", capture_path.c_str());
    return 1;
  }
  log("replay: frame %u, %u levels, %u memory ranges", (unsigned)capture.frame,
      (unsigned)capture.loaded_levels.size(), (unsigned)capture.memory.size());
  // levels.txt: the levels to load, one per line, when fewer than the capture names draw the same
  // frame (vita/scripts/replay.py finds them on the desktop), to save memory
  const std::string levels_path = std::string(kData) + "/replay/levels.txt";
  if (file_exists(levels_path.c_str())) {
    capture.used_levels.clear();
    for (auto& line : split_lines(file_util::read_text_file(levels_path))) {
      if (!line.empty()) {
        capture.used_levels.push_back(line);
        log("replay: loads %s (levels.txt)", line.c_str());
      }
    }
  }

  // unpack-hashes: log what the loader unpacks from each level, to compare with render-replay
  // --unpack-hashes on the desktop, and stop
  if (file_exists((std::string(kData) + "/replay/unpack-hashes").c_str())) {
    const std::string dir = fr3_dir(capture.game);
    for (auto& name : FrameReplay(std::move(capture)).levels()) {
      const std::string path = dir + "/" + name + ".fr3";
      for (auto& line : fr3_unpack_hashes(path)) {
        log("unpack: %s %s", name.c_str(), line.c_str());
      }
    }
    return 0;
  }

  if (!can_compile) {
    log("replay: without libshacccg.suprx vitaGL can't compile shaders; checking the data only");
    const auto game = capture.game;
    int result = check_levels(FrameReplay(std::move(capture)), game);
    log("replay: data OK, stopped before drawing");
    return result;
  }

  // The shaders are in the VPK, at the same path as in the repository.
  file_util::setup_project_path(fs::path("app0:"), true);

  constexpr int MB = 1024 * 1024;
  if (vglInitWithCustomSizes(4 * MB, kWidth, kHeight, 40 * MB, 96 * MB, 16 * MB, 1 * MB,
                             SCE_GXM_MULTISAMPLE_NONE)) {
    log("replay: vitaGL lowered the resolution below %dx%d", kWidth, kHeight);
  }
  log("replay: GL_VERSION=%s", (const char*)glGetString(GL_VERSION));

  const auto version = capture.game;
  g_game_version = version;  // the loader's per-game choices read it
  auto texture_pool = std::make_shared<TexturePool>(version);
  auto loader = std::make_shared<Loader>(fs::path(fr3_dir(version)), level_count(version));
  log("replay: creating the renderer (compiles the shaders), heap %u MB used", heap_mb());
  OpenGLRenderer renderer(texture_pool, loader, version);
  log("replay: renderer created, heap %u MB used", heap_mb());
  // multidraw: draw the background with glMultiDrawElements's stand-in instead of an index list
  // made each frame (vita:replay --multidraw), to compare the two
  if (file_exists((std::string(kData) + "/replay/multidraw").c_str())) {
    renderer.set_no_multidraw(false);
    log("replay: multidraw on");
  }
  // only.txt: draw only these kinds of renderers (render-replay --only), one per line
  const std::string only_path = std::string(kData) + "/replay/only.txt";
  if (file_exists(only_path.c_str())) {
    std::vector<std::string> only;
    for (auto& line : split_lines(file_util::read_text_file(only_path))) {
      if (!line.empty()) {
        only.push_back(line);
      }
    }
    log("replay: %d bucket renderers on (only.txt)", renderer.enable_only(only));
  }
  FrameReplay replay(std::move(capture));
  log("replay: loading levels, heap %u MB used", heap_mb());
  replay.prepare(*loader, *texture_pool);
  log("replay: levels loaded, heap %u MB used", heap_mb());
  // gpu-hashes: hash the tie vertex buffers as vitaGL holds them (its buffer name points at the
  // data), to compare with render-replay --unpack-hashes
  if (file_exists((std::string(kData) + "/replay/gpu-hashes").c_str())) {
    struct VboHead {
      void* ptr;
      int32_t size;
    };
    for (auto& name : replay.levels()) {
      auto* level = loader->get_tfrag3_level(name);
      if (!level) {
        continue;
      }
      for (int geo = 0; geo < tfrag3::TIE_GEOS; geo++) {
        for (size_t i = 0; i < level->tie_data[geo].size(); i++) {
          auto* head = reinterpret_cast<const VboHead*>(level->tie_data[geo][i].vertex_buffer);
          const size_t count = head->size / sizeof(tfrag3::PreloadedVertex);
          auto& cpu_indices = level->level->tie_trees[geo][i].unpacked.indices;
          auto* ihead = reinterpret_cast<const VboHead*>(level->tie_data[geo][i].index_buffer);
          u64 h1 = 1469598103934665603ull, h2 = 1469598103934665603ull;
          for (size_t k = 0; k < cpu_indices.size() * 4; k++) {
            h1 = (h1 ^ ((const u8*)cpu_indices.data())[k]) * 1099511628211ull;
          }
          for (int k = 0; k < ihead->size; k++) {
            h2 = (h2 ^ ((const u8*)ihead->ptr)[k]) * 1099511628211ull;
          }
          log("gpu: %s tie %d %u: %u cpu indices %016llx, gpu %d bytes %016llx", name.c_str(), geo,
              (unsigned)i, (unsigned)cpu_indices.size(), (unsigned long long)h1, (int)ihead->size,
              (unsigned long long)h2);
          log("gpu: %s tie %d %u: %u vertices %016llx at %p", name.c_str(), geo, (unsigned)i,
              (unsigned)count,
              (unsigned long long)preloaded_vertex_hash(
                  static_cast<const tfrag3::PreloadedVertex*>(head->ptr), count),
              head->ptr);
        }
      }
    }
  }
  // Vita3K loses what an open file holds when it crashes: close the renderer's log here, and
  // start another for the frames
  lg::finish();
  lg::set_file("replay-lg-frames.log", false, false, kData);
  lg::set_flush_level(lg::level::trace);

  RenderOptions options;
  options.game_res_w = kWidth;
  options.game_res_h = kHeight;
  options.window_framebuffer_width = kWidth;
  options.window_framebuffer_height = kHeight;
  options.draw_region_width = kWidth;
  options.draw_region_height = kHeight;
  options.msaa_samples = 1;

  const SceUInt64 start = sceKernelGetProcessTimeWide();
  uint32_t frame = 0;
  bool shot_ready = false;
  for (;;) {
    replay.render(renderer, options);
    vglSwapBuffers(GL_FALSE);
    frame++;
    if (frame == 1) {
      log("replay: first frame drawn");
    }
    // vita:replay takes its screenshot once this is in the log
    // (or after 5 s of frames, when the frames are slow)
    if (!shot_ready && (frame == kShotFrame ||
                        (frame >= 2 && sceKernelGetProcessTimeWide() - start >= 5000000ull))) {
      shot_ready = true;
      log("replay: %u frames drawn, ready for the screenshot", (unsigned)frame);
    }
    SceCtrlData pad{};
    sceCtrlPeekBufferPositive(0, &pad, 1);
    if (pad.buttons & SCE_CTRL_START) {
      break;
    }
    const SceUInt64 now = sceKernelGetProcessTimeWide();
    if (now - start >= kRunSeconds * 1000000ull) {
      break;
    }
  }
  log("replay: %u frames in %.1f s", (unsigned)frame,
      (sceKernelGetProcessTimeWide() - start) / 1e6);
  return 0;
}

}  // namespace

int main() {
  vita_log::open("ux0:data/opengoal/replay.log");
  log("replay: built %s %s", __DATE__, __TIME__);
  const bool shacccg =
      file_exists("ur0:data/libshacccg.suprx") || file_exists("ur0:data/external/libshacccg.suprx");
  log("replay: libshacccg.suprx %s", shacccg ? "found" : "not found");
  lg::initialize();
  // the renderer's own log, and assertion failures
  lg::set_file("replay-lg.log", false, false, "ux0:data/opengoal");
  lg::set_flush_level(lg::level::trace);
  std::set_terminate([] {
    auto e = std::current_exception();
    try {
      if (e) {
        std::rethrow_exception(e);
      }
      log("replay: terminate without an exception");
    } catch (const std::exception& ex) {
      log("replay: uncaught exception: %s", ex.what());
    } catch (...) {
      log("replay: uncaught exception");
    }
    vita_log::close();
    sceKernelExitProcess(3);
  });
  int result = 1;
  try {
    result = run(shacccg);
  } catch (const std::exception& e) {
    log("replay: exception: %s", e.what());
  }
  log("replay: exit %d", result);
  vita_log::close();
  sceKernelExitProcess(result);
  return result;
}
