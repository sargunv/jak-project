/*!
 * render-replay: draw a frame capture (game/graphics/opengl_renderer/FrameCapture.h) with the
 * desktop renderer and save a screenshot, without running the game.
 *
 *   render-replay out/frame-01000.fcap -o frame.png --width 960 --height 544
 *
 * It loads the capture's levels from out/<game>/fr3, so the data must be the one the capture was
 * made with. The PS Vita's replay app does the same with vitaGL (vita/replay/).
 */

#include <memory>
#include <string>

#include "common/goal_constants.h"
#include "common/log/log.h"
#include "common/util/FileUtil.h"

#include "game/graphics/gl.h"
#include "game/graphics/opengl_renderer/FrameReplay.h"
#include "game/graphics/opengl_renderer/OpenGLRenderer.h"
#include "game/graphics/texture/TexturePool.h"

#include "third-party/CLI11.hpp"
#include "third-party/SDL/include/SDL3/SDL.h"

namespace {
int level_count(GameVersion version) {
  switch (version) {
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
}  // namespace

int main(int argc, char** argv) {
  std::string capture_path;
  std::string output = "replay.png";
  std::string project_path;
  int width = 960;
  int height = 544;
  int msaa = 1;
  int frames = 3;

  CLI::App app{"Draw an OpenGOAL frame capture"};
  app.add_option("capture", capture_path, "The .fcap file");
  app.add_option("-o,--output", output, "Screenshot to write (PNG)");
  app.add_option("--width", width, "Internal resolution width");
  app.add_option("--height", height, "Internal resolution height");
  app.add_option("--msaa", msaa, "MSAA samples");
  app.add_option("--frames", frames,
                 "Times to draw the capture before the screenshot, for effects that use the "
                 "previous frame");
  app.add_option("--proj-path", project_path, "The jak-project folder");
  std::vector<std::string> levels;
  app.add_option("--levels", levels,
                 "Load only these of the capture's levels (default: the ones it looked up)");
  std::vector<std::string> only;
  app.add_option(
      "--only", only,
      "Draw only these kinds of bucket renderers (tfrag, tie, shrub, tex, merc, generic, "
      "sprite, ocean, other) or bucket renderers by name (l0-tfrag-tie)");
  bool no_multidraw = false;
  app.add_flag("--no-multidraw", no_multidraw,
               "One draw per background draw, from an index list made each frame, as on the Vita");
  std::string unpack_hashes;
  app.add_option("--unpack-hashes", unpack_hashes,
                 "Print hashes of an fr3 file's unpacked background trees and exit");
  std::vector<std::string> memory;
  app.add_option("--memory", memory,
                 "Print what fr3 files hold once loaded and unpacked, by kind, and exit");
  CLI11_PARSE(app, argc, argv);
  if (!memory.empty()) {
    for (auto& path : memory) {
      printf("%s\n", path.c_str());
      for (auto& line : fr3_memory_report(path)) {
        printf("  %s\n", line.c_str());
      }
    }
    return 0;
  }
  if (!unpack_hashes.empty()) {
    for (auto& line : fr3_unpack_hashes(unpack_hashes)) {
      printf("%s\n", line.c_str());
    }
    return 0;
  }

  lg::initialize();
  if (!file_util::setup_project_path(
          project_path.empty() ? std::nullopt : std::optional(fs::path(project_path)))) {
    lg::error("render-replay: couldn't find the project folder");
    return 1;
  }

  FrameCapture capture;
  if (!read_frame_capture(capture_path, &capture)) {
    lg::error("render-replay: couldn't read {}", capture_path);
    return 1;
  }

  if (!SDL_Init(SDL_INIT_VIDEO)) {
    lg::error("render-replay: SDL_Init: {}", SDL_GetError());
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#else
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
  SDL_Window* window =
      SDL_CreateWindow("render-replay", width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!window) {
    lg::error("render-replay: SDL_CreateWindow: {}", SDL_GetError());
    return 1;
  }
  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (!context || !SDL_GL_MakeCurrent(window, context)) {
    lg::error("render-replay: no OpenGL context: {}", SDL_GetError());
    return 1;
  }
  gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress);

  const auto version = capture.game;
  auto texture_pool = std::make_shared<TexturePool>(version);
  auto loader = std::make_shared<Loader>(
      file_util::get_jak_project_dir() / "out" / game_version_names[version] / "fr3",
      level_count(version));
  OpenGLRenderer renderer(texture_pool, loader, version);
  renderer.set_no_multidraw(no_multidraw);
  if (!only.empty()) {
    lg::info("render-replay: {} bucket renderers on", renderer.enable_only(only));
  }

  if (!levels.empty()) {
    capture.used_levels = levels;
  }
  FrameReplay replay(std::move(capture));
  replay.prepare(*loader, *texture_pool);

  RenderOptions options;
  options.game_res_w = width;
  options.game_res_h = height;
  options.window_framebuffer_width = width;
  options.window_framebuffer_height = height;
  options.draw_region_width = width;
  options.draw_region_height = height;
  options.msaa_samples = msaa;
  for (int i = 0; i < frames; i++) {
    const bool last = i == frames - 1;
    options.save_screenshot = last;
    options.internal_res_screenshot = last;
    options.screenshot_path = output;
    replay.render(renderer, options);
    SDL_GL_SwapWindow(window);
  }
  lg::info("render-replay: wrote {}", output);

  SDL_GL_DestroyContext(context);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
