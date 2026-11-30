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

std::vector<std::string> fr3_memory_report(const std::string& fr3_path) {
  std::vector<std::string> result;
  auto data = file_util::read_binary_file(fr3_path);
  auto decompressed = compression::decompress_zstd(data.data(), data.size());
  Serializer ser(decompressed.data(), decompressed.size());
  tfrag3::Level level;
  level.serialize(ser);
  constexpr double MB = 1024. * 1024.;
  auto line = [&](const char* what, size_t bytes, const std::string& extra = "") {
    result.push_back(fmt::format("{:<28s} {:8.2f} MB{}", what, bytes / MB, extra));
  };
  line("file (zstd)", data.size());
  line("decompressed", decompressed.size());

  // textures: RGBA8 as uploaded, the mip chain glGenerateMipmap adds, and DXT. A texture is DXT1
  // when every texel is opaque or fully transparent, DXT5 otherwise.
  size_t tex_bytes = 0, tex_mips = 0, dxt_bytes = 0, n_dxt1 = 0, n_dxt5 = 0;
  for (auto& tex : level.textures) {
    size_t level_bytes = (size_t)tex.w * tex.h * 4;
    tex_bytes += level_bytes;
    size_t dxt = 0;
    bool binary_alpha = true;
    for (u32 texel : tex.data) {
      u8 a = texel >> 24;
      // PS2 alpha: 0x80 is opaque
      if (a != 0 && a < 0x7f) {
        binary_alpha = false;
        break;
      }
    }
    int w = tex.w, h = tex.h;
    while (true) {
      tex_mips += (size_t)w * h * 4;
      size_t blocks = (size_t)((w + 3) / 4) * ((h + 3) / 4);
      dxt += blocks * (binary_alpha ? 8 : 16);
      if (w == 1 && h == 1) {
        break;
      }
      w = std::max(1, w / 2);
      h = std::max(1, h / 2);
    }
    dxt_bytes += dxt;
    (binary_alpha ? n_dxt1 : n_dxt5)++;
  }
  line("textures RGBA8", tex_bytes, fmt::format(" ({} textures)", level.textures.size()));
  line("textures RGBA8 + mips", tex_mips);
  line("textures DXT + mips", dxt_bytes, fmt::format(" ({} DXT1, {} DXT5)", n_dxt1, n_dxt5));
  size_t idx_tex = 0;
  for (auto& tex : level.index_textures) {
    idx_tex += tex.index_data.size() + 256 * 4;
  }
  line("index textures", idx_tex);

  // geometry, packed (as read) and unpacked (what the loader uploads)
  size_t packed = 0, tfrag_v = 0, tfrag_i = 0, tie_v = 0, tie_i = 0, shrub_v = 0, shrub_i = 0;
  tfrag3::MemoryUsageTracker tracker;
  level.memory_usage(&tracker);
  for (int c = 0; c < tfrag3::MemoryUsageCategory::NUM_CATEGORIES; c++) {
    if (c != tfrag3::MemoryUsageCategory::TEXTURE &&
        c != tfrag3::MemoryUsageCategory::SPECIAL_TEXTURE) {
      packed += tracker.data[c];
    }
  }
  line("geometry and the rest", packed);
  for (auto& trees : level.tfrag_trees) {
    for (auto& tree : trees) {
      tree.unpack();
      tfrag_v += tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex);
      tfrag_i += tree.unpacked.indices.size() * sizeof(u32);
      tree.unpacked = {};
    }
  }
  std::string tie_by_lod;
  for (int geo = 0; geo < tfrag3::TIE_GEOS; geo++) {
    size_t lod_bytes = 0;
    for (auto& tree : level.tie_trees[geo]) {
      tree.unpack();
      lod_bytes += tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex) +
                   tree.unpacked.indices.size() * sizeof(u32);
      tie_v += tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex);
      tie_i += tree.unpacked.indices.size() * sizeof(u32);
      tree.unpacked = {};
    }
    tie_by_lod += fmt::format("{}{:.2f}", geo ? ", " : "", lod_bytes / MB);
  }
  for (auto& tree : level.shrub_trees) {
    tree.unpack();
    shrub_v += tree.unpacked.vertices.size() * sizeof(tfrag3::ShrubGpuVertex);
    shrub_i += tree.indices.size() * sizeof(u32);
    tree.unpacked = {};
  }
  line("tfrag unpacked vertices", tfrag_v);
  line("tfrag unpacked indices", tfrag_i);
  line("tie unpacked vertices", tie_v);
  line("tie unpacked indices", tie_i,
       fmt::format(" (vertices and indices by LOD: {} MB)", tie_by_lod));
  line("shrub unpacked vertices", shrub_v);
  line("shrub indices", shrub_i);
  line("merc vertices", level.merc_data.vertices.size() * sizeof(tfrag3::MercVertex));
  line("merc indices", level.merc_data.indices.size() * sizeof(u32));
  return result;
}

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
