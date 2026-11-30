#pragma once

/*!
 * Frame captures: what the renderer needs to draw one frame again without the game running.
 *
 * A capture holds the parts of EE memory the renderer reads for that frame (the DMA chain, and the
 * texture pages that the chain's texture uploads describe), the VRAM slot map of the texture pool
 * at the start of the frame, and the levels the loader had loaded. Replaying it means loading the
 * same levels from out/<game>/fr3, putting the memory back at the same addresses, restoring the
 * slot map and calling OpenGLRenderer::render on the chain.
 *
 * The desktop game writes captures when OG_FRAME_CAPTURE_FRAMES is set (opengl.cpp).
 * render-replay (desktop) and the Vita's replay app draw them.
 */

#include <set>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "common/util/Serializer.h"
#include "common/versions/versions.h"

#include "game/graphics/texture/TexturePool.h"

struct FrameCapture {
  static constexpr u32 kMagic = 0x50414346;  // "FCAP"
  static constexpr u32 kVersion = 2;

  struct MemoryRange {
    u32 addr = 0;
    std::vector<u8> data;
  };

  GameVersion game = GameVersion::Jak1;
  u64 frame = 0;
  u32 dma_offset = 0;    // offset of the first DMA tag
  u32 offset_of_s7 = 0;  // where the symbol table is, for #f checks in texture pages
  float pmode_alp = 1.f;
  std::vector<std::string> loaded_levels;
  std::vector<std::string> active_levels;
  // the loaded levels this frame drew from: a replay needs only these
  std::vector<std::string> used_levels;
  std::vector<MemoryRange> memory;
  TexturePoolVramState vram;

  void serialize(Serializer& ser);
  // the size of the memory the ranges need: the end of the highest range
  u32 memory_size() const;
  // put the ranges at their addresses in memory, which is memory_size() bytes or larger
  void fill_memory(u8* memory) const;
};

/*!
 * Collects the parts of EE memory the renderer reads in one frame.
 */
class FrameCaptureRecorder {
 public:
  // every tag and every transfer of the chain
  void add_dma_chain(const u8* memory, u32 offset);
  // what TexturePool::handle_upload_now reads for a texture page
  void add_texture_page(const u8* memory, u32 page, u32 s7);
  void add_range(u32 addr, u32 size);
  // a level a renderer looked up this frame
  void note_level(const std::string& name) { m_levels.insert(name); }
  std::vector<std::string> used_levels() const { return {m_levels.begin(), m_levels.end()}; }

  // merged ranges, with their contents copied from memory
  std::vector<FrameCapture::MemoryRange> copy_ranges(const u8* memory) const;

 private:
  void add_goal_string(const u8* memory, u32 ptr);
  std::vector<std::pair<u32, u32>> m_ranges;  // begin, end
  std::set<std::string> m_levels;
};

bool write_frame_capture(const std::string& path, FrameCapture& capture);
bool read_frame_capture(const std::string& path, FrameCapture* capture);
