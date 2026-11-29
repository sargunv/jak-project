#include "FrameReplay.h"

#include <algorithm>
#include <cstring>

#include "common/log/log.h"

#include "fmt/ranges.h"

FrameReplay::FrameReplay(FrameCapture capture) : m_capture(std::move(capture)) {
  u32 begin = UINT32_MAX;
  u32 end = 0;
  for (auto& range : m_capture.memory) {
    begin = std::min(begin, range.addr);
    end = std::max(end, range.addr + (u32)range.data.size());
  }
  if (begin > end) {
    begin = end = 0;
  }
  // keep 16-byte alignment, which the renderers' loads of quadwords expect
  m_memory_begin = begin & ~0xfu;
  m_memory.resize(end - m_memory_begin + 32);
  // the same alignment as in EE memory, which vector doesn't promise (newlib's malloc gives 8)
  m_span = (u8*)(((uintptr_t)m_memory.data() + 15) & ~(uintptr_t)15);
  for (auto& range : m_capture.memory) {
    memcpy(m_span + (range.addr - m_memory_begin), range.data.data(), range.data.size());
  }
}

u8* FrameReplay::memory_base() {
  // The renderers add EE addresses to this, and only read inside the captured span.
  return m_span - m_memory_begin;
}

std::vector<std::string> FrameReplay::levels() const {
  // The loaded levels the frame drew from (merc models of the common level count as "used" too,
  // so keep to the loaded ones). The others only take memory.
  std::vector<std::string> result;
  for (auto& name : m_capture.loaded_levels) {
    if (std::find(m_capture.used_levels.begin(), m_capture.used_levels.end(), name) !=
        m_capture.used_levels.end()) {
      result.push_back(name);
    }
  }
  return result;
}

void FrameReplay::prepare(Loader& loader, TexturePool& texture_pool) {
  loader.set_want_levels(levels());
  loader.update_blocking(texture_pool);
  loader.set_active_levels(m_capture.active_levels);
  texture_pool.restore_vram_state(m_capture.vram);
  lg::info("frame replay: frame {}, levels loaded: {}, memory {:#x}-{:#x} ({} KB)", m_capture.frame,
           fmt::join(loader.loaded_level_names(), ", "), m_memory_begin,
           m_memory_begin + m_memory.size(), m_memory.size() / 1024);
}

void FrameReplay::render(OpenGLRenderer& renderer, RenderOptions options) {
  options.ee_main_memory = memory_base();
  options.offset_of_s7 = m_capture.offset_of_s7;
  options.pmode_alp_register = m_capture.pmode_alp;
  renderer.render(DmaFollower(memory_base(), m_capture.dma_offset), options);
}
