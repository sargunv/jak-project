#pragma once

#include <vector>

#include "common/dma/dma_chain_read.h"

#include "game/graphics/opengl_renderer/FrameCapture.h"
#include "game/graphics/opengl_renderer/OpenGLRenderer.h"
#include "game/graphics/opengl_renderer/loader/Loader.h"

/*!
 * Draws a frame capture (FrameCapture.h) again: the desktop's render-replay and the Vita's replay
 * app share this.
 */
// One line per background tree of an fr3 file: a hash of the vertices and indices the loader
// unpacks, to compare the 32-bit Vita's unpacking with the desktop's.
std::vector<std::string> fr3_unpack_hashes(const std::string& fr3_path);
// The same hash of vertices as fr3_unpack_hashes, for vertices read back from the GPU
u64 preloaded_vertex_hash(const tfrag3::PreloadedVertex* vertices, size_t count);

class FrameReplay {
 public:
  explicit FrameReplay(FrameCapture capture);
  const FrameCapture& capture() const { return m_capture; }
  // the levels a replay loads
  std::vector<std::string> levels() const;

  // Load the capture's levels (blocks until they're loaded) and restore its VRAM slots.
  void prepare(Loader& loader, TexturePool& texture_pool);

  // Draw the capture once. Fills in the memory, the symbol table and PCRTC fields of options.
  void render(OpenGLRenderer& renderer, RenderOptions options);

 private:
  FrameCapture m_capture;
  // only the span of EE memory the capture covers, so a replay needs little memory
  std::vector<u8> m_memory;
  u8* m_span = nullptr;
  u32 m_memory_begin = 0;
  u8* memory_base();
};
