#include "FrameReplay.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "common/custom_data/Tfrag3Data.h"
#include "common/log/log.h"
#include "common/util/FileUtil.h"
#include "common/util/compress.h"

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

namespace {
u64 fnv1a(const void* data, size_t size, u64 h = 1469598103934665603ull) {
  const auto* p = static_cast<const u8*>(data);
  for (size_t i = 0; i < size; i++) {
    h = (h ^ p[i]) * 1099511628211ull;
  }
  return h;
}

u64 hash_vector(const std::vector<u32>& v) {
  return fnv1a(v.data(), v.size() * sizeof(u32));
}

// field by field: the struct has padding
template <typename V>
u64 hash_vector(const std::vector<V>& v) {
  u64 h = 1469598103934665603ull;
  for (auto& x : v) {
    h = fnv1a(&x.x, sizeof(x.x), h);
    h = fnv1a(&x.y, sizeof(x.y), h);
    h = fnv1a(&x.z, sizeof(x.z), h);
    h = fnv1a(&x.s, sizeof(x.s), h);
    h = fnv1a(&x.t, sizeof(x.t), h);
    if constexpr (std::is_same_v<V, tfrag3::PreloadedVertex>) {
      h = fnv1a(&x.color_index, sizeof(x.color_index), h);
      h = fnv1a(&x.nor, sizeof(x.nor), h);
      h = fnv1a(&x.r, 4, h);
    } else {
      h = fnv1a(&x.color_index, sizeof(x.color_index), h);
      h = fnv1a(x.rgba_base, 3, h);
    }
  }
  return h;
}
}  // namespace

u64 preloaded_vertex_hash(const tfrag3::PreloadedVertex* vertices, size_t count) {
  return hash_vector(std::vector<tfrag3::PreloadedVertex>(vertices, vertices + count));
}

std::vector<std::string> fr3_unpack_hashes(const std::string& fr3_path) {
  std::vector<std::string> result;
  auto data = file_util::read_binary_file(fr3_path);
  auto decompressed = compression::decompress_zstd(data.data(), data.size());
  Serializer ser(decompressed.data(), decompressed.size());
  tfrag3::Level level;
  level.serialize(ser);
  for (int geo = 0; geo < tfrag3::TFRAG_GEOS; geo++) {
    for (size_t i = 0; i < level.tfrag_trees[geo].size(); i++) {
      auto& tree = level.tfrag_trees[geo][i];
      tree.unpack();
      result.push_back(
          fmt::format("tfrag {} {}: {} vertices {:016x}, {} indices {:016x}", geo, i,
                      tree.unpacked.vertices.size(), hash_vector(tree.unpacked.vertices),
                      tree.unpacked.indices.size(), hash_vector(tree.unpacked.indices)));
      tree.unpacked = {};
    }
  }
  for (int geo = 0; geo < tfrag3::TIE_GEOS; geo++) {
    for (size_t i = 0; i < level.tie_trees[geo].size(); i++) {
      auto& tree = level.tie_trees[geo][i];
      tree.unpack();
      result.push_back(
          fmt::format("tie {} {}: {} vertices {:016x}, {} indices {:016x}", geo, i,
                      tree.unpacked.vertices.size(), hash_vector(tree.unpacked.vertices),
                      tree.unpacked.indices.size(), hash_vector(tree.unpacked.indices)));
      tree.unpacked = {};
    }
  }
  for (size_t i = 0; i < level.shrub_trees.size(); i++) {
    auto& tree = level.shrub_trees[i];
    tree.unpack();
    result.push_back(fmt::format("shrub {}: {} vertices {:016x}, {} indices {:016x}", i,
                                 tree.unpacked.vertices.size(), hash_vector(tree.unpacked.vertices),
                                 tree.indices.size(), hash_vector(tree.indices)));
    tree.unpacked = {};
  }
  return result;
}
