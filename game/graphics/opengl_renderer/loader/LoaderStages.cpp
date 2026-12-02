#include "LoaderStages.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "Loader.h"

#include "common/global_profiler/GlobalProfiler.h"
#ifdef __vita__
#include "common/log/log.h"
#endif

constexpr float LOAD_BUDGET = 4.5f;

/*!
 * Upload a texture to the GPU, and give it to the pool.
 */
#ifdef __vita__
namespace {
/*!
 * The PS Vita's level textures are DXT5, with their mipmaps: a quarter of the video memory of
 * RGBA8 (docs/vita/ROADMAP.md, "Memory"). vitaGL compresses each level as it's given (stb_dxt);
 * it can't make mipmaps of a compressed texture, so they're made here with a 2x2 box filter, as
 * glGenerateMipmap does.
 *
 * The chain stops at the last level that's 4 texels or more each way: vitaGL compresses whole 4x4
 * blocks only, so it writes nothing for a 2x2 or 1x1 level (whatever was in that memory gets
 * sampled: the pink and black lines along the edges of background polygons, where the GPU picks
 * the smallest level) and reads past the rows of a 4x2 one. sce_gxm then samples the last level
 * given for anything smaller. Returns false for a texture too small for one block.
 */
bool upload_dxt5_with_mips(const tfrag3::Texture& tex) {
  int w = tex.w, h = tex.h;
  if (w < 4 || h < 4) {
    return false;
  }
  std::vector<u32> level(tex.data.begin(), tex.data.end());
  std::vector<u32> next;
  for (int mip = 0;; mip++) {
    glTexImage2D(GL_TEXTURE_2D, mip, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT, w, h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, level.data());
    if (w < 8 || h < 8) {
      break;
    }
    const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
    next.resize((size_t)nw * nh);
    for (int y = 0; y < nh; y++) {
      for (int x = 0; x < nw; x++) {
        const int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
        const int y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
        const u32 t[4] = {level[y0 * w + x0], level[y0 * w + x1], level[y1 * w + x0],
                          level[y1 * w + x1]};
        u32 out = 0;
        for (int c = 0; c < 32; c += 8) {
          u32 sum = 0;
          for (u32 texel : t) {
            sum += (texel >> c) & 0xff;
          }
          out |= ((sum + 2) / 4) << c;
        }
        next[y * nw + x] = out;
      }
    }
    level.swap(next);
    w = nw;
    h = nh;
  }
  return true;
}
}  // namespace

// vita_display.cpp: allocations vitaGL gave up on so far
extern "C" unsigned og_vitagl_failed_allocations();

/*!
 * glBufferData into buffer (bound to target here) that tells whether vitaGL got the memory. When it
 * can't find size bytes in one piece (video memory, its main memory pool, then the heap), it
 * leaves the buffer without memory (vita/patches/vitagl-alloc-failures.patch). The buffer is then
 * deleted and its name set to 0, which the renderers (Tie3, Shrub, TFragment) take as "don't draw
 * this tree": the level plays without that geometry instead of the GPU reading from address 0.
 */
void vita_buffer_data(GLenum target,
                      GLuint& buffer,
                      size_t size,
                      const void* data,
                      GLenum usage,
                      const char* what) {
  const unsigned failed = og_vitagl_failed_allocations();
  glBindBuffer(target, buffer);
  glBufferData(target, size, data, usage);
  if (og_vitagl_failed_allocations() != failed) {
    glGetError();  // a GL_OUT_OF_MEMORY, if vitaGL set one: the renderers' check needn't report it
    lg::error("[vita] loader: no memory in one piece for a {} buffer of {:.1f} MB, not drawn", what,
              size / (1024.0 * 1024.0));
    glDeleteBuffers(1, &buffer);
    buffer = 0;
  }
}

/*!
 * Where the Vita cuts a tree's n vertices into pieces of at most max_verts, given cover: cover[v] >
 * 0 (summed from 0 to v) when some strip uses vertices v - 1 and v. A piece may start only at a
 * vertex no strip uses together with the one before, so every strip's vertices are in one piece.
 * Returns the first vertex of each piece and, last, n. A tree of at most max_verts is one piece.
 * (vitaGL needs each buffer in one piece of memory: strip's shrub tree is 30 MB, and Klaww's tie
 * tree 24 MB, which it doesn't find once a few levels have come and gone.)
 */
std::vector<u32> chunk_starts(u32 n, const std::vector<s32>& cover, u32 max_verts) {
  std::vector<u32> starts = {0};
  if (n <= max_verts) {
    if (n) {
      starts.push_back(n);
    }
    return starts;
  }
  std::vector<bool> can_start(n + 1);
  s32 sum = 0;
  for (u32 v = 0; v <= n; v++) {
    sum += cover[v];
    can_start[v] = sum == 0;
  }
  u32 start = 0;
  while (start < n) {
    u32 cut = std::min(n, start + max_verts);
    if (cut < n) {
      while (cut > start && !can_start[cut]) {
        cut--;
      }
      if (cut == start) {  // a strip longer than a piece: the piece grows to its end
        cut = std::min(n, start + max_verts);
        while (cut < n && !can_start[cut]) {
          cut++;
        }
      }
    }
    starts.push_back(cut);
    start = cut;
  }
  return starts;
}

/*!
 * Adds the strips of indices [idx, idx + count) (restarted with UINT32_MAX) to cover
 * (chunk_starts).
 */
void cover_strips(const u32* idx, u32 count, std::vector<s32>& cover) {
  u32 i = 0;
  while (i < count) {
    u32 lo = UINT32_MAX, hi = 0;
    for (; i < count && idx[i] != UINT32_MAX; i++) {
      lo = std::min(lo, idx[i]);
      hi = std::max(hi, idx[i]);
    }
    if (lo < hi) {
      cover[lo + 1]++;
      cover[hi + 1]--;
    }
    i++;  // the restart
  }
}

std::vector<u32> shrub_chunk_starts(const tfrag3::ShrubTree& tree, u32 max_verts) {
  const u32 n = tree.packed_vertices.total_vertex_count;  // (not unpacked: ShrubLoadStage)
  if (n <= max_verts) {
    return chunk_starts(n, {}, max_verts);
  }
  std::vector<s32> cover(n + 2, 0);
  for (const auto& draw : tree.static_draws) {
    cover_strips(tree.indices.data() + draw.first_index_index, draw.num_indices, cover);
  }
  return chunk_starts(n, cover, max_verts);
}

/*!
 * Calls f(piece, strip, length) for each strip of indices [idx, idx + count), restarts left out,
 * with the piece (starts, from chunk_starts) its vertices are in.
 */
template <typename F>
void for_each_strip(const u32* idx, u32 count, const std::vector<u32>& starts, F&& f) {
  u32 i = 0;
  while (i < count) {
    const u32 first = i;
    for (; i < count && idx[i] != UINT32_MAX; i++) {
    }
    if (i > first) {
      const u32 piece =
          std::upper_bound(starts.begin(), starts.end(), idx[first]) - starts.begin() - 1;
      f(std::min<u32>(piece, starts.size() - 2), idx + first, i - first);
    }
    i++;  // the restart
  }
}

/*!
 * Splits draws [begin, end) (their indices in indices) by the piece (starts) of each strip: each
 * draw becomes a draw per piece it uses, appended to out (its indices to out_indices, made the
 * piece's own, and its piece to draw_chunk), with its visibility groups split the same way. Every
 * strip must be in one piece (chunk_starts).
 */
void split_strip_draws(const std::vector<tfrag3::StripDraw>& draws,
                       size_t begin,
                       size_t end,
                       const std::vector<u32>& indices,
                       const std::vector<u32>& starts,
                       std::vector<tfrag3::StripDraw>& out,
                       std::vector<u32>& out_indices,
                       std::vector<u16>& draw_chunk) {
  const u32 pieces = starts.size() - 1;
  // a draw's strips and visibility groups, per piece
  struct Part {
    std::vector<u32> indices;
    std::vector<tfrag3::StripDraw::VisGroup> groups;
    u32 group_inds = 0, group_tris = 0, tris = 0;
  };
  std::vector<Part> parts(pieces);
  for (size_t d = begin; d < end; d++) {
    const auto& draw = draws[d];
    const u32* idx = indices.data() + draw.unpacked.idx_of_first_idx_in_full_buffer;
    for (const auto& grp : draw.vis_groups) {
      for_each_strip(idx, grp.num_inds, starts, [&](u32 p, const u32* strip, u32 len) {
        auto& part = parts[p];
        for (u32 k = 0; k < len; k++) {
          part.indices.push_back(strip[k] - starts[p]);
        }
        part.indices.push_back(UINT32_MAX);
        part.group_inds += len + 1;
        part.group_tris += len >= 3 ? len - 2 : 0;
      });
      for (auto& part : parts) {
        if (part.group_inds) {
          auto g = grp;
          g.num_inds = part.group_inds;
          g.num_tris = part.group_tris;
          part.groups.push_back(g);
          part.tris += part.group_tris;
          part.group_inds = part.group_tris = 0;
        }
      }
      idx += grp.num_inds;
    }
    for (u32 p = 0; p < pieces; p++) {
      auto& part = parts[p];
      if (part.groups.empty()) {
        continue;
      }
      auto& o = out.emplace_back();
      o.mode = draw.mode;
      o.tree_tex_id = draw.tree_tex_id;
      o.unpacked.idx_of_first_idx_in_full_buffer = out_indices.size();
      o.vis_groups = std::move(part.groups);
      o.num_triangles = part.tris;
      out_indices.insert(out_indices.end(), part.indices.begin(), part.indices.end());
      draw_chunk.push_back(p);
      part = Part();
    }
  }
}

/*!
 * Cuts a tie tree (its indices unpacked) into pieces of at most max_verts vertices, as shrubs are:
 * each draw becomes a draw per piece it uses, with its strips in that piece, their indices made the
 * piece's own, and its visibility groups split the same way; the wind draws too. The tree's draws,
 * indices and categories are replaced; draw_chunk and wind_chunk get each new draw's piece.
 * Returns the pieces' first vertices (chunk_starts). Draws keep their order, so only the order of
 * strips inside a draw changes. A tree of one piece, or of triangles, is left as it is.
 */
std::vector<u32> split_tie_tree(tfrag3::TieTree& tree,
                                u32 max_verts,
                                std::vector<u16>& draw_chunk,
                                std::vector<u16>& wind_chunk) {
  const u32 n = tree.packed_vertices.color_indices.size();
  // the packed indices aren't read again (the renderer draws from unpacked.indices)
  for (auto& draw : tree.static_draws) {
    std::vector<tfrag3::StripDraw::VertexRun>().swap(draw.runs);
    std::vector<u32>().swap(draw.plain_indices);
  }
  std::vector<u32> starts;
  if (n > max_verts && tree.use_strips) {
    std::vector<s32> cover(n + 2, 0);
    for (const auto& draw : tree.static_draws) {
      u32 count = 0;
      for (const auto& grp : draw.vis_groups) {
        count += grp.num_inds;
      }
      cover_strips(tree.unpacked.indices.data() + draw.unpacked.idx_of_first_idx_in_full_buffer,
                   count, cover);
    }
    for (const auto& draw : tree.instanced_wind_draws) {
      cover_strips(draw.vertex_index_stream.data(), draw.vertex_index_stream.size(), cover);
    }
    starts = chunk_starts(n, cover, max_verts);
  } else {
    starts = chunk_starts(n, {}, UINT32_MAX);
  }
  const u32 pieces = std::max<size_t>(1, starts.size() - 1);
  if (pieces == 1) {
    draw_chunk.assign(tree.static_draws.size(), 0);
    wind_chunk.assign(tree.instanced_wind_draws.size(), 0);
    return starts;
  }

  std::vector<tfrag3::StripDraw> draws;
  std::array<u32, tfrag3::kNumTieCategories + 1> categories;
  draw_chunk.clear();
  // In place when it can be: a draw's split indices are its strips again, each with its restart,
  // so when every strip of the draw already ends in one they take exactly its own indices' room,
  // and the draws keep their order (the categories are consecutive ranges of draws). A second list
  // the size of the first (Jak 3's rail trees: 7.5 MB each) didn't fit in the level heap once a
  // few levels had come and gone.
  bool in_place = tree.category_draw_indices[0] == 0 &&
                  tree.category_draw_indices[tfrag3::kNumTieCategories] == tree.static_draws.size();
  for (size_t d = 0; in_place && d < tree.static_draws.size(); d++) {
    const auto& draw = tree.static_draws[d];
    const u32* idx = tree.unpacked.indices.data() + draw.unpacked.idx_of_first_idx_in_full_buffer;
    for (const auto& grp : draw.vis_groups) {
      in_place = in_place && grp.num_inds > 0 && idx[grp.num_inds - 1] == UINT32_MAX;
      idx += grp.num_inds;
    }
  }
  if (in_place) {
    std::vector<u32> local_in, local_out;
    std::vector<tfrag3::StripDraw> one(1);
    for (int c = 0; c < tfrag3::kNumTieCategories; c++) {
      categories[c] = draws.size();
      for (u32 d = tree.category_draw_indices[c]; d < tree.category_draw_indices[c + 1]; d++) {
        const u32 first = tree.static_draws[d].unpacked.idx_of_first_idx_in_full_buffer;
        u32 count = 0;
        for (const auto& grp : tree.static_draws[d].vis_groups) {
          count += grp.num_inds;
        }
        local_in.assign(tree.unpacked.indices.begin() + first,
                        tree.unpacked.indices.begin() + first + count);
        one[0] = tree.static_draws[d];
        one[0].unpacked.idx_of_first_idx_in_full_buffer = 0;
        local_out.clear();
        const size_t before = draws.size();
        split_strip_draws(one, 0, 1, local_in, starts, draws, local_out, draw_chunk);
        // (fewer only if the draw had empty strips, two restarts in a row: the rest are restarts,
        // which no draw's range reaches)
        ASSERT(local_out.size() <= count);
        local_out.resize(count, UINT32_MAX);
        std::copy(local_out.begin(), local_out.end(), tree.unpacked.indices.begin() + first);
        for (size_t k = before; k < draws.size(); k++) {
          draws[k].unpacked.idx_of_first_idx_in_full_buffer += first;
        }
      }
    }
  } else {
    std::vector<u32> indices;
    indices.reserve(tree.unpacked.indices.size() + tree.static_draws.size() * pieces);
    for (int c = 0; c < tfrag3::kNumTieCategories; c++) {
      categories[c] = draws.size();
      split_strip_draws(tree.static_draws, tree.category_draw_indices[c],
                        tree.category_draw_indices[c + 1], tree.unpacked.indices, starts, draws,
                        indices, draw_chunk);
    }
    tree.unpacked.indices = std::move(indices);
  }
  categories[tfrag3::kNumTieCategories] = draws.size();
  tree.static_draws = std::move(draws);
  tree.category_draw_indices = categories;

  // wind draws: each instance group's strips split the same way
  std::vector<tfrag3::InstancedStripDraw> wind;
  wind_chunk.clear();
  std::vector<tfrag3::InstancedStripDraw> wind_parts(pieces);
  std::vector<u32> group_count(pieces);
  for (const auto& draw : tree.instanced_wind_draws) {
    u32 off = 0;
    for (const auto& grp : draw.instance_groups) {
      std::fill(group_count.begin(), group_count.end(), 0);
      for_each_strip(draw.vertex_index_stream.data() + off, grp.num, starts,
                     [&](u32 p, const u32* strip, u32 len) {
                       auto& stream = wind_parts[p].vertex_index_stream;
                       for (u32 k = 0; k < len; k++) {
                         stream.push_back(strip[k] - starts[p]);
                       }
                       stream.push_back(UINT32_MAX);
                       group_count[p] += len + 1;
                       wind_parts[p].num_triangles += len >= 3 ? len - 2 : 0;
                     });
      for (u32 p = 0; p < pieces; p++) {
        if (group_count[p]) {
          auto g = grp;
          g.num = group_count[p];
          wind_parts[p].instance_groups.push_back(g);
        }
      }
      off += grp.num;
    }
    for (u32 p = 0; p < pieces; p++) {
      auto& part = wind_parts[p];
      if (part.instance_groups.empty()) {
        continue;
      }
      part.mode = draw.mode;
      part.tree_tex_id = draw.tree_tex_id;
      wind.push_back(std::move(part));
      wind_chunk.push_back(p);
      part = tfrag3::InstancedStripDraw();
    }
  }
  tree.instanced_wind_draws = std::move(wind);
  return starts;
}

/*!
 * Cuts a tfrag tree (unpacked) into pieces of at most max_verts vertices, as split_tie_tree does a
 * tie tree. draw_chunk gets each new draw's piece. Returns the pieces' first vertices.
 */
std::vector<u32> split_tfrag_tree(tfrag3::TfragTree& tree,
                                  u32 max_verts,
                                  std::vector<u16>& draw_chunk) {
  const u32 n = tree.unpacked.vertices.size();
  for (auto& draw : tree.draws) {  // only unpack() reads them
    std::vector<tfrag3::StripDraw::VertexRun>().swap(draw.runs);
    std::vector<u32>().swap(draw.plain_indices);
  }
  std::vector<u32> starts;
  if (n > max_verts && tree.use_strips) {
    std::vector<s32> cover(n + 2, 0);
    for (const auto& draw : tree.draws) {
      u32 count = 0;
      for (const auto& grp : draw.vis_groups) {
        count += grp.num_inds;
      }
      cover_strips(tree.unpacked.indices.data() + draw.unpacked.idx_of_first_idx_in_full_buffer,
                   count, cover);
    }
    starts = chunk_starts(n, cover, max_verts);
  } else {
    starts = chunk_starts(n, {}, UINT32_MAX);
  }
  if (starts.size() <= 2) {
    draw_chunk.assign(tree.draws.size(), 0);
    return starts;
  }
  std::vector<u32> indices;
  indices.reserve(tree.unpacked.indices.size() + tree.draws.size() * (starts.size() - 1));
  std::vector<tfrag3::StripDraw> draws;
  draw_chunk.clear();
  split_strip_draws(tree.draws, 0, tree.draws.size(), tree.unpacked.indices, starts, draws, indices,
                    draw_chunk);
  tree.draws = std::move(draws);
  tree.unpacked.indices = std::move(indices);
  return starts;
}

// 4 MB of shrub vertices per piece
constexpr u32 kShrubChunkVerts = 4 * 1024 * 1024 / sizeof(tfrag3::ShrubGpuVertex);
// and of tie vertices (counted as PreloadedVertex, as before the 20-byte TieGpuVertex: 2.5 MB)
constexpr u32 kTieChunkVerts = 4 * 1024 * 1024 / sizeof(tfrag3::PreloadedVertex);

/*!
 * A tie vertex as the Vita's GPU gets it (tfrag3::TieGpuVertex), its tint added to tints.
 * Counts the s and t that aren't exact in 16 bits, and the tints past kTieGpuTints (none in the
 * three games' levels).
 */
struct TieGpuStats {
  u32 inexact_st = 0;
  u32 extra_tints = 0;
};
void to_tie_gpu_vertex(const tfrag3::PreloadedVertex& in,
                       tfrag3::TieGpuVertex& out,
                       std::vector<u32>& tints,
                       TieGpuStats& stats) {
  out.x = in.x;
  out.y = in.y;
  out.z = in.z;
  const auto st = [&](float f) {
    const float scaled = f / tfrag3::kTieGpuTexScale;
    const float clamped = std::clamp(scaled, -32768.f, 32767.f);
    const s16 result = (s16)std::lrint(clamped);
    if ((float)result != scaled) {
      stats.inexact_st++;
    }
    return result;
  };
  out.s = st(in.s);
  out.t = st(in.t);
  const u32 tint = in.r | (in.g << 8) | (in.b << 16) | (in.a << 24);
  u32 tint_idx = std::find(tints.begin(), tints.end(), tint) - tints.begin();
  if (tint_idx == tints.size()) {
    if (tints.size() < tfrag3::kTieGpuTints) {
      tints.push_back(tint);
    } else {
      stats.extra_tints++;
      tint_idx = tfrag3::kTieGpuTints - 1;
    }
  }
  out.color_and_tint = (in.color_index & ((1 << tfrag3::kTieGpuColorBits) - 1)) |
                       (tint_idx << tfrag3::kTieGpuColorBits);
  // the 10-bit normal (pack_to_gl_normal), octahedral
  float n[3];
  for (int k = 0; k < 3; k++) {
    int c = (in.nor >> (10 * k)) & 0x3ff;
    if (c & 0x200) {
      c -= 0x400;
    }
    n[k] = c;
  }
  const float l1 = std::abs(n[0]) + std::abs(n[1]) + std::abs(n[2]);
  float u = 0, v = 0;
  if (l1 > 0) {
    u = n[0] / l1;
    v = n[1] / l1;
    if (n[2] < 0) {
      const float fu = (1.f - std::abs(v)) * (u >= 0 ? 1.f : -1.f);
      const float fv = (1.f - std::abs(u)) * (v >= 0 ? 1.f : -1.f);
      u = fu;
      v = fv;
    }
  }
  out.oct_u = (s8)std::lrint(u * 127.f);
  out.oct_v = (s8)std::lrint(v * 127.f);
}
#endif

u64 add_texture(TexturePool& pool, const tfrag3::Texture& tex, bool is_common) {
  GLuint gl_tex;
  glActiveTexture(GL_TEXTURE0);
  glGenTextures(1, &gl_tex);
  glBindTexture(GL_TEXTURE_2D, gl_tex);
#ifdef __vita__
  // OG_VITA_DXT=0: RGBA8, as on the desktop
  static const bool dxt = !getenv("OG_VITA_DXT") || getenv("OG_VITA_DXT")[0] != '0';
  if (!dxt || !upload_dxt5_with_mips(tex)) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex.w, tex.h, 0, GL_RGBA, GL_UNSIGNED_INT_8_8_8_8_REV,
                 tex.data.data());
    glGenerateMipmap(GL_TEXTURE_2D);
  }
#else
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex.w, tex.h, 0, GL_RGBA, GL_UNSIGNED_INT_8_8_8_8_REV,
               tex.data.data());
  glGenerateMipmap(GL_TEXTURE_2D);
#endif
  float aniso = 0.0f;
  glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &aniso);
  glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, aniso);
  if (tex.load_to_pool) {
    TextureInput in;
    in.debug_page_name = tex.debug_tpage_name;
    in.debug_name = tex.debug_name;
    in.w = tex.w;
    in.h = tex.h;
    in.gpu_texture = gl_tex;
    in.common = is_common;
    in.id = PcTextureId::from_combo_id(tex.combo_id);
    in.src_data = (const u8*)tex.data.data();
    pool.give_texture(in);
  }

  return gl_tex;
}

class TextureLoaderStage : public LoaderStage {
 public:
  TextureLoaderStage() : LoaderStage("texture") {}
  bool run(Timer& timer, LoaderInput& data) override {
    constexpr int MAX_TEX_BYTES_PER_FRAME = 1024 * 1024;

    int bytes_this_run = 0;
    int tex_this_run = 0;
    if (data.lev_data->textures.size() < data.lev_data->level->textures.size()) {
      std::unique_lock<std::mutex> tpool_lock(data.tex_pool->mutex());
      while (data.lev_data->textures.size() < data.lev_data->level->textures.size()) {
        auto& tex = data.lev_data->level->textures[data.lev_data->textures.size()];
        data.lev_data->textures.push_back(add_texture(*data.tex_pool, tex, false));
        bytes_this_run += tex.w * tex.h * 4;
        tex_this_run++;
        if (tex_this_run > 20) {
          break;
        }
        if (bytes_this_run > MAX_TEX_BYTES_PER_FRAME || timer.getMs() > LOAD_BUDGET) {
          break;
        }
      }
    }
    return data.lev_data->textures.size() == data.lev_data->level->textures.size();
  }
  void reset() override {}
};

class TfragLoadStage : public LoaderStage {
 public:
  TfragLoadStage() : LoaderStage("tfrag") {}
  bool run(Timer& timer, LoaderInput& data) override {
    if (m_done) {
      return true;
    }

    if (data.lev_data->level->tfrag_trees.front().empty()) {
      m_done = true;
      return true;
    }

#ifdef __vita__
    // The Vita: each tree in pieces of at most 4 MB (split_tfrag_tree), a piece's buffer made and
    // filled per call. m_next_vert counts the pieces of tree m_next_tree.
    {
      auto& trees = data.lev_data->level->tfrag_trees;
      while (m_next_geo < tfrag3::TFRAG_GEOS && m_next_tree >= trees[m_next_geo].size()) {
        m_next_geo++;
        m_next_tree = 0;
      }
      if (m_next_geo >= tfrag3::TFRAG_GEOS) {
        m_done = true;
        return true;
      }
      auto& in_tree = trees[m_next_geo][m_next_tree];
      auto& chunks_out = data.lev_data->tfrag_chunks[m_next_geo];
      if (chunks_out.size() <= m_next_tree) {
        auto& chunks = chunks_out.emplace_back();
        chunks.starts = split_tfrag_tree(in_tree, kTieChunkVerts, chunks.draw_chunk);
        chunks.buffers.assign(std::max<size_t>(1, chunks.starts.size()) - 1, 0);
        data.lev_data->tfrag_vertex_data[m_next_geo].push_back(0);
        m_next_vert = 0;
        return false;
      }
      auto& chunks = chunks_out[m_next_tree];
      if (m_next_vert < chunks.buffers.size()) {
        const u32 first = chunks.starts[m_next_vert], end = chunks.starts[m_next_vert + 1];
        GLuint& buffer = chunks.buffers[m_next_vert];
        glGenBuffers(1, &buffer);
        vita_buffer_data(GL_ARRAY_BUFFER, buffer, (end - first) * sizeof(tfrag3::PreloadedVertex),
                         in_tree.unpacked.vertices.data() + first, GL_STATIC_DRAW, "tfrag vertex");
        m_next_vert++;
        return false;
      }
      m_next_tree++;
      m_next_vert = 0;
      return false;
    }
#endif

    if (!m_opengl_created) {
      for (int geo = 0; geo < tfrag3::TFRAG_GEOS; geo++) {
        auto& in_trees = data.lev_data->level->tfrag_trees[geo];
        for (auto& in_tree : in_trees) {
          GLuint& tree_out = data.lev_data->tfrag_vertex_data[geo].emplace_back();
          glGenBuffers(1, &tree_out);
#ifdef __vita__
          vita_buffer_data(GL_ARRAY_BUFFER, tree_out,
                           in_tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex),
                           nullptr, GL_STATIC_DRAW, "tfrag vertex");
#else
          glBindBuffer(GL_ARRAY_BUFFER, tree_out);
          glBufferData(GL_ARRAY_BUFFER,
                       in_tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex), nullptr,
                       GL_STATIC_DRAW);
#endif
        }
      }
      m_opengl_created = true;
      return false;
    }

    constexpr u32 CHUNK_SIZE = 32768;
    u32 uploaded_bytes = 0;
    [[maybe_unused]] u32 unique_buffers = 0;

    while (true) {
      bool complete_tree;

      if (data.lev_data->level->tfrag_trees[m_next_geo].empty()) {
        complete_tree = true;
      } else {
        const auto& tree = data.lev_data->level->tfrag_trees[m_next_geo][m_next_tree];
        u32 end_vert_in_tree = tree.unpacked.vertices.size();
        // the number of vertices we'd need to finish the tree right now
        size_t num_verts_left_in_tree = end_vert_in_tree - m_next_vert;
        size_t start_vert_for_chunk;
        size_t end_vert_for_chunk;

        if (num_verts_left_in_tree > CHUNK_SIZE) {
          complete_tree = false;
          // should only do partial
          start_vert_for_chunk = m_next_vert;
          end_vert_for_chunk = start_vert_for_chunk + CHUNK_SIZE;
          m_next_vert += CHUNK_SIZE;
        } else {
          // should do all!
          start_vert_for_chunk = m_next_vert;
          end_vert_for_chunk = end_vert_in_tree;
          complete_tree = true;
        }

        glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->tfrag_vertex_data[m_next_geo][m_next_tree]);
        u32 upload_size =
            (end_vert_for_chunk - start_vert_for_chunk) * sizeof(tfrag3::PreloadedVertex);
#ifdef __vita__
        if (data.lev_data->tfrag_vertex_data[m_next_geo][m_next_tree])  // 0: no memory for it
#endif
          glBufferSubData(GL_ARRAY_BUFFER, start_vert_for_chunk * sizeof(tfrag3::PreloadedVertex),
                          upload_size, tree.unpacked.vertices.data() + start_vert_for_chunk);
        uploaded_bytes += upload_size;
      }

      if (complete_tree) {
        unique_buffers++;
        // and move on to next tree
        m_next_vert = 0;
        m_next_tree++;
        if (m_next_tree >= data.lev_data->level->tfrag_trees[m_next_geo].size()) {
          m_next_tree = 0;
          m_next_geo++;
          if (m_next_geo >= tfrag3::TFRAG_GEOS) {
            m_next_tree = true;
            m_next_tree = 0;
            m_next_geo = 0;
            m_next_vert = 0;
            m_done = true;
            return true;
          }
        }
        return false;
      }

      if (timer.getMs() > LOAD_BUDGET || (uploaded_bytes / 1024) > 2048) {
        return false;
      }
    }
  }

  void reset() override {
    m_done = false;
    m_opengl_created = false;
    m_next_geo = 0;
    m_next_tree = 0;
    m_next_vert = 0;
  }

 private:
  bool m_done = false;
  bool m_opengl_created = false;
  u32 m_next_geo = 0;
  u32 m_next_tree = 0;
  u32 m_next_vert = 0;
};

class ShrubLoadStage : public LoaderStage {
 public:
  ShrubLoadStage() : LoaderStage("shrub") {}
  bool run(Timer& timer, LoaderInput& data) override {
    if (m_done) {
      return true;
    }

    if (data.lev_data->level->shrub_trees.empty()) {
      m_done = true;
      return true;
    }

#ifdef __vita__
    // The Vita: each tree in pieces (shrub_chunk_starts), each piece's buffer filled with its
    // vertices, unpacked here (the loader didn't) 1 MB at a time. m_next_vert counts the pieces of
    // tree m_next_tree.
    auto& trees = data.lev_data->level->shrub_trees;
    if (!m_opengl_created) {
      data.lev_data->shrub_chunks.clear();
      for (auto& tree : trees) {
        auto& chunks = data.lev_data->shrub_chunks.emplace_back();
        chunks.starts = shrub_chunk_starts(tree, kShrubChunkVerts);
        chunks.buffers.assign(chunks.starts.size() - 1, 0);
        data.lev_data->shrub_vertex_data.push_back(0);
      }
      m_opengl_created = true;
      m_next_tree = 0;
      m_next_vert = 0;
      return false;
    }
    u32 uploaded = 0;
    while (m_next_tree < trees.size()) {
      auto& chunks = data.lev_data->shrub_chunks[m_next_tree];
      if (m_next_vert + 1 >= chunks.starts.size()) {
        m_next_tree++;
        m_next_vert = 0;
        continue;
      }
      const u32 first = chunks.starts[m_next_vert], end = chunks.starts[m_next_vert + 1];
      GLuint& buffer = chunks.buffers[m_next_vert];
      glGenBuffers(1, &buffer);
      vita_buffer_data(GL_ARRAY_BUFFER, buffer, (end - first) * sizeof(tfrag3::ShrubGpuVertex),
                       nullptr, GL_STATIC_DRAW, "shrub vertex");
      if (buffer) {  // 0: no memory for it
        // filled 1 MB at a time: a block of a piece's size can be missing too
        constexpr u32 kFill = 32768;
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        for (u32 v = first; v < end; v += kFill) {
          const u32 v_end = std::min(end, v + kFill);
          m_piece.resize(v_end - v);
          trees[m_next_tree].unpack_range(v, v_end, m_piece.data());
          glBufferSubData(GL_ARRAY_BUFFER, (v - first) * sizeof(tfrag3::ShrubGpuVertex),
                          (v_end - v) * sizeof(tfrag3::ShrubGpuVertex), m_piece.data());
        }
      }
      uploaded += (end - first) * sizeof(tfrag3::ShrubGpuVertex);
      m_next_vert++;
      if (timer.getMs() > LOAD_BUDGET || uploaded > 4 * 1024 * 1024) {
        return false;
      }
    }
    std::vector<tfrag3::ShrubGpuVertex>().swap(m_piece);
    m_done = true;
    return true;
#endif

    if (!m_opengl_created) {
      for (auto& in_tree : data.lev_data->level->shrub_trees) {
        GLuint& tree_out = data.lev_data->shrub_vertex_data.emplace_back();
        glGenBuffers(1, &tree_out);
#ifdef __vita__
        vita_buffer_data(GL_ARRAY_BUFFER, tree_out,
                         in_tree.unpacked.vertices.size() * sizeof(tfrag3::ShrubGpuVertex), nullptr,
                         GL_STATIC_DRAW, "shrub vertex");
#else
        glBindBuffer(GL_ARRAY_BUFFER, tree_out);
        glBufferData(GL_ARRAY_BUFFER,
                     in_tree.unpacked.vertices.size() * sizeof(tfrag3::ShrubGpuVertex), nullptr,
                     GL_STATIC_DRAW);
#endif
      }
      m_opengl_created = true;
      return false;
    }

    constexpr u32 CHUNK_SIZE = 32768;
    u32 uploaded_bytes = 0;

    while (true) {
      const auto& tree = data.lev_data->level->shrub_trees[m_next_tree];
      u32 end_vert_in_tree = tree.unpacked.vertices.size();
      // the number of vertices we'd need to finish the tree right now
      size_t num_verts_left_in_tree = end_vert_in_tree - m_next_vert;
      size_t start_vert_for_chunk;
      size_t end_vert_for_chunk;

      bool complete_tree;

      if (num_verts_left_in_tree > CHUNK_SIZE) {
        complete_tree = false;
        // should only do partial
        start_vert_for_chunk = m_next_vert;
        end_vert_for_chunk = start_vert_for_chunk + CHUNK_SIZE;
        m_next_vert += CHUNK_SIZE;
      } else {
        // should do all!
        start_vert_for_chunk = m_next_vert;
        end_vert_for_chunk = end_vert_in_tree;
        complete_tree = true;
      }

      glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->shrub_vertex_data[m_next_tree]);
      u32 upload_size =
          (end_vert_for_chunk - start_vert_for_chunk) * sizeof(tfrag3::ShrubGpuVertex);
#ifdef __vita__
      if (data.lev_data->shrub_vertex_data[m_next_tree])  // 0: no memory for it
#endif
        glBufferSubData(GL_ARRAY_BUFFER, start_vert_for_chunk * sizeof(tfrag3::ShrubGpuVertex),
                        upload_size, tree.unpacked.vertices.data() + start_vert_for_chunk);
      uploaded_bytes += upload_size;

      if (complete_tree) {
        // and move on to next tree
        m_next_vert = 0;
        m_next_tree++;
        if (m_next_tree >= data.lev_data->level->shrub_trees.size()) {
          m_done = true;
          return true;
        }
      }

      if (timer.getMs() > LOAD_BUDGET || (uploaded_bytes / 128) > 2048) {
        return false;
      }
    }
  }

  void reset() override {
    m_done = false;
    m_opengl_created = false;
    m_next_tree = 0;
    m_next_vert = 0;
  }

 private:
  bool m_done = false;
  bool m_opengl_created = false;
  u32 m_next_tree = 0;
  u32 m_next_vert = 0;
#ifdef __vita__
  std::vector<tfrag3::ShrubGpuVertex> m_piece;  // the piece being uploaded, unpacked
#endif
};

class TieLoadStage : public LoaderStage {
 public:
  TieLoadStage() : LoaderStage("tie") {}
  bool run(Timer& timer, LoaderInput& data) override {
    if (m_done) {
      return true;
    }

    if (data.lev_data->level->tie_trees.front().empty()) {
      m_done = true;
      return true;
    }

#ifdef __vita__
    // The Vita has no memory to unpack every tree at once (Loader.cpp leaves tie trees packed),
    // nor, after a few levels have come and gone, a block of one tree's size (Klaww's is 24 MB):
    // each tree is cut into pieces of at most 4 MB (split_tie_tree), and each call gives one piece
    // its GPU buffer, filled 1 MB of vertices at a time (unpacked into m_piece). A tree's packed
    // vertices are dropped once its last piece is up. Tie3 reads the indices. m_next_vert counts
    // the pieces of tree m_next_tree.
    if (!m_opengl_created) {
      auto evt = scoped_prof("tie-unpack-upload");
      auto& trees = data.lev_data->level->tie_trees;
      while (m_next_geo < tfrag3::TIE_GEOS && m_next_tree >= trees[m_next_geo].size()) {
        m_next_geo++;
        m_next_tree = 0;
      }
      if (m_next_geo < tfrag3::TIE_GEOS) {
        auto& in_tree = trees[m_next_geo][m_next_tree];
        auto& geo_out = data.lev_data->tie_data[m_next_geo];
        if (geo_out.size() <= m_next_tree) {
          // the big ones, for the memory budget (Jak 3's rail levels: 45 and 30 MB, each
          // instance's vertices apart)
          const size_t tie_bytes =
              in_tree.packed_vertices.color_indices.size() * sizeof(tfrag3::TieGpuVertex);
          if (tie_bytes >= 4 * 1024 * 1024) {
            lg::info("[vita] loader: {} tie tree {}: {:.1f} MB of vertices",
                     data.lev_data->level->level_name, m_next_tree, tie_bytes / (1024. * 1024.));
          }
          in_tree.unpack_indices();
          LevelData::TieOpenGL& tree_out = geo_out.emplace_back();
          tree_out.chunk_starts =
              split_tie_tree(in_tree, kTieChunkVerts, tree_out.draw_chunk, tree_out.wind_chunk);
          tree_out.chunk_buffers.assign(std::max<size_t>(1, tree_out.chunk_starts.size()) - 1, 0);
          // no index buffer: Tie3 draws from the index list it makes each frame (no_multidraw)
          tree_out.vertex_buffer = 0;
          tree_out.index_buffer = 0;
          m_next_vert = 0;
          return false;
        }
        LevelData::TieOpenGL& tree_out = geo_out[m_next_tree];
        if (m_next_vert < tree_out.chunk_buffers.size()) {
          const u32 first = tree_out.chunk_starts[m_next_vert];
          const u32 end = tree_out.chunk_starts[m_next_vert + 1];
          GLuint& buffer = tree_out.chunk_buffers[m_next_vert];
          glGenBuffers(1, &buffer);
          vita_buffer_data(GL_ARRAY_BUFFER, buffer, (end - first) * sizeof(tfrag3::TieGpuVertex),
                           nullptr, GL_STATIC_DRAW, "tie vertex");
          if (buffer) {                    // 0: no memory for it
            constexpr u32 kPiece = 32768;  // 1 MB of vertices unpacked, 0.6 MB for the GPU
            glBindBuffer(GL_ARRAY_BUFFER, buffer);
            for (u32 v = first; v < end; v += kPiece) {
              const u32 v_end = std::min(end, v + kPiece);
              m_piece.resize(v_end - v);
              m_gpu_piece.resize(v_end - v);
              in_tree.unpack_range(v, v_end, m_piece.data());
              for (u32 i = 0; i < v_end - v; i++) {
                to_tie_gpu_vertex(m_piece[i], m_gpu_piece[i], tree_out.tints, m_gpu_stats);
              }
              glBufferSubData(GL_ARRAY_BUFFER, (v - first) * sizeof(tfrag3::TieGpuVertex),
                              (v_end - v) * sizeof(tfrag3::TieGpuVertex), m_gpu_piece.data());
            }
          }
          m_next_vert++;
          return false;
        }
        if (m_gpu_stats.inexact_st || m_gpu_stats.extra_tints) {
          lg::warn(
              "[vita] loader: {} tie tree {}: {} texture coordinates rounded to 16 bits, {} "
              "vertices with a tint past the first {}",
              data.lev_data->level->level_name, m_next_tree, m_gpu_stats.inexact_st,
              m_gpu_stats.extra_tints, tfrag3::kTieGpuTints);
        }
        m_gpu_stats = {};
        in_tree.packed_vertices = {};
        m_next_tree++;
        m_next_vert = 0;
        return false;
      }
      std::vector<tfrag3::PreloadedVertex>().swap(m_piece);
      std::vector<tfrag3::TieGpuVertex>().swap(m_gpu_piece);
      m_opengl_created = true;
      m_verts_done = true;
      m_indices_done = true;
      m_next_geo = 0;
      m_next_tree = 0;
      m_next_vert = 0;
    }
#endif

    if (!m_opengl_created) {
      auto evt = scoped_prof("tie-opengl-create");
      for (int geo = 0; geo < tfrag3::TIE_GEOS; geo++) {
        auto& in_trees = data.lev_data->level->tie_trees[geo];
        for (auto& in_tree : in_trees) {
          LevelData::TieOpenGL& tree_out = data.lev_data->tie_data[geo].emplace_back();
          glGenBuffers(1, &tree_out.vertex_buffer);
          glBindBuffer(GL_ARRAY_BUFFER, tree_out.vertex_buffer);
          glBufferData(GL_ARRAY_BUFFER,
                       in_tree.unpacked.vertices.size() * sizeof(tfrag3::PreloadedVertex), nullptr,
                       GL_STATIC_DRAW);

          glGenBuffers(1, &tree_out.index_buffer);
          glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, tree_out.index_buffer);
          glBufferData(GL_ELEMENT_ARRAY_BUFFER, in_tree.unpacked.indices.size() * sizeof(u32),
                       nullptr, GL_STATIC_DRAW);
        }
      }
      m_opengl_created = true;
      return false;
    }

    if (!m_verts_done) {
      auto evt = scoped_prof("tie-verts");
      constexpr u32 CHUNK_SIZE = 32768;
      u32 uploaded_bytes = 0;

      while (true) {
        const auto& tree = data.lev_data->level->tie_trees[m_next_geo][m_next_tree];
        u32 end_vert_in_tree = tree.unpacked.vertices.size();
        // the number of vertices we'd need to finish the tree right now
        size_t num_verts_left_in_tree = end_vert_in_tree - m_next_vert;
        size_t start_vert_for_chunk;
        size_t end_vert_for_chunk;

        bool complete_tree;

        if (num_verts_left_in_tree > CHUNK_SIZE) {
          complete_tree = false;
          // should only do partial
          start_vert_for_chunk = m_next_vert;
          end_vert_for_chunk = start_vert_for_chunk + CHUNK_SIZE;
          m_next_vert += CHUNK_SIZE;
        } else {
          // should do all!
          start_vert_for_chunk = m_next_vert;
          end_vert_for_chunk = end_vert_in_tree;
          complete_tree = true;
        }

        glBindBuffer(GL_ARRAY_BUFFER,
                     data.lev_data->tie_data[m_next_geo][m_next_tree].vertex_buffer);
        u32 upload_size =
            (end_vert_for_chunk - start_vert_for_chunk) * sizeof(tfrag3::PreloadedVertex);
        {
          auto bsd = scoped_prof(fmt::format("buffer-{}k", upload_size / 1024).c_str());
          glBufferSubData(GL_ARRAY_BUFFER, start_vert_for_chunk * sizeof(tfrag3::PreloadedVertex),
                          upload_size, tree.unpacked.vertices.data() + start_vert_for_chunk);
        }

        uploaded_bytes += upload_size;

        if (complete_tree) {
          // and move on to next tree
          m_next_vert = 0;
          m_next_tree++;
          if (m_next_tree >= data.lev_data->level->tie_trees[m_next_geo].size()) {
            m_next_tree = 0;
            m_next_geo++;
            while (m_next_geo < tfrag3::TIE_GEOS &&
                   data.lev_data->level->tie_trees[m_next_geo].empty()) {
              m_next_geo++;
            }
            if (m_next_geo >= tfrag3::TIE_GEOS) {
              m_verts_done = true;
              m_next_tree = 0;
              m_next_geo = 0;
              m_next_vert = 0;
              return false;
            }
          }
        }

        if (timer.getMs() > LOAD_BUDGET || (uploaded_bytes / 1024) > 2048) {
          return false;
        }
      }
    }

    if (!m_wind_indices_done) {
      auto evt = scoped_prof("tie-wind");
      bool abort = false;
      for (; m_next_geo < tfrag3::TIE_GEOS; m_next_geo++) {
        auto& geo_trees = data.lev_data->level->tie_trees[m_next_geo];
        for (; m_next_tree < geo_trees.size(); m_next_tree++) {
          if (abort) {
            return false;
          }
          auto& in_tree = geo_trees[m_next_tree];
          auto& out_tree = data.lev_data->tie_data[m_next_geo][m_next_tree];
          size_t wind_idx_buffer_len = 0;
          for (auto& draw : in_tree.instanced_wind_draws) {
            wind_idx_buffer_len += draw.vertex_index_stream.size();
          }
          if (wind_idx_buffer_len > 0) {
            out_tree.has_wind = true;
            glGenBuffers(1, &out_tree.wind_indices);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out_tree.wind_indices);
            std::vector<u32> temp;
            temp.resize(wind_idx_buffer_len);
            u32 off = 0;
            for (auto& draw : in_tree.instanced_wind_draws) {
              memcpy(temp.data() + off, draw.vertex_index_stream.data(),
                     draw.vertex_index_stream.size() * sizeof(u32));
              off += draw.vertex_index_stream.size();
            }

            glBufferData(GL_ELEMENT_ARRAY_BUFFER, wind_idx_buffer_len * sizeof(u32), temp.data(),
                         GL_STATIC_DRAW);
            abort = true;
          }
        }
        m_next_tree = 0;
      }

      m_wind_indices_done = true;
      m_next_geo = 0;
      m_next_vert = 0;
      m_next_tree = 0;

      if (timer.getMs() > LOAD_BUDGET) {
        return false;
      }
    }

#ifdef __vita__
    // the indices went up with the vertices
    m_done = true;
    return true;
#endif

    if (!m_indices_done) {
      auto evt = scoped_prof("tie-ind");
      constexpr u32 CHUNK_SIZE = 32768 * 8;
      u32 uploaded_bytes = 0;

      while (true) {
        const auto& tree = data.lev_data->level->tie_trees[m_next_geo][m_next_tree];
        u32 end_ind_in_tree = tree.unpacked.indices.size();
        // the number of indices we'd need to finish the tree right now
        size_t num_inds_left_in_tree = end_ind_in_tree - m_next_vert;
        size_t start_ind_for_chunk;
        size_t end_ind_for_chunk;

        bool complete_tree;

        if (num_inds_left_in_tree > CHUNK_SIZE) {
          complete_tree = false;
          // should only do partial
          start_ind_for_chunk = m_next_vert;
          end_ind_for_chunk = start_ind_for_chunk + CHUNK_SIZE;
          m_next_vert += CHUNK_SIZE;
        } else {
          // should do all!
          start_ind_for_chunk = m_next_vert;
          end_ind_for_chunk = end_ind_in_tree;
          complete_tree = true;
        }

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,
                     data.lev_data->tie_data[m_next_geo][m_next_tree].index_buffer);
        u32 upload_size = (end_ind_for_chunk - start_ind_for_chunk) * sizeof(u32);
        glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, start_ind_for_chunk * sizeof(u32), upload_size,
                        tree.unpacked.indices.data() + start_ind_for_chunk);
        uploaded_bytes += upload_size;

        if (complete_tree) {
          // and move on to next tree
          m_next_vert = 0;
          m_next_tree++;
          if (m_next_tree >= data.lev_data->level->tie_trees[m_next_geo].size()) {
            m_next_tree = 0;
            m_next_geo++;
            while (m_next_geo < tfrag3::TIE_GEOS &&
                   data.lev_data->level->tie_trees[m_next_geo].empty()) {
              m_next_geo++;
            }
            if (m_next_geo >= tfrag3::TIE_GEOS) {
              m_indices_done = true;
              m_next_tree = 0;
              m_next_geo = 0;
              m_next_vert = 0;
              m_done = true;
              return true;
            }
          }
        }

        if (timer.getMs() > LOAD_BUDGET || (uploaded_bytes / 1024) > 2048) {
          return false;
        }
      }
    }

    return false;
  }

  void reset() override {
    m_done = false;
    m_opengl_created = false;
    m_next_geo = 0;
    m_next_tree = 0;
    m_next_vert = 0;
    m_verts_done = false;
    m_indices_done = false;
    m_wind_indices_done = false;
#ifdef __vita__
    m_gpu_stats = {};
#endif
  }

 private:
  bool m_done = false;
  bool m_opengl_created = false;
  bool m_verts_done = false;
  bool m_indices_done = false;
  bool m_wind_indices_done = false;
  u32 m_next_geo = 0;
  u32 m_next_tree = 0;
  u32 m_next_vert = 0;
#ifdef __vita__
  std::vector<tfrag3::PreloadedVertex> m_piece;  // the vertices being uploaded, unpacked
  std::vector<tfrag3::TieGpuVertex> m_gpu_piece;  // and as the GPU gets them
  TieGpuStats m_gpu_stats;                        // to_tie_gpu_vertex's counts for this tree
#endif
};

class CollideLoaderStage : public LoaderStage {
 public:
  CollideLoaderStage() : LoaderStage("collide") {}
  bool run(Timer& /*timer*/, LoaderInput& data) override {
    if (m_done) {
      return true;
    }
#ifdef __vita__
    // the Vita's loader drops the collision mesh (Loader.cpp): no buffer
    if (data.lev_data->level->collision.vertices.empty()) {
      data.lev_data->collide_vertices = 0;
      m_done = true;
      return true;
    }
#endif
    if (!m_opengl_created) {
      glGenBuffers(1, &data.lev_data->collide_vertices);
      glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->collide_vertices);
      glBufferData(
          GL_ARRAY_BUFFER,
          data.lev_data->level->collision.vertices.size() * sizeof(tfrag3::CollisionMesh::Vertex),
          nullptr, GL_STATIC_DRAW);
      m_opengl_created = true;
      return false;
    }

    u32 start = m_vtx;
    u32 end = std::min((u32)data.lev_data->level->collision.vertices.size(), start + 32768);
    glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->collide_vertices);
    glBufferSubData(GL_ARRAY_BUFFER, start * sizeof(tfrag3::CollisionMesh::Vertex),
                    (end - start) * sizeof(tfrag3::CollisionMesh::Vertex),
                    data.lev_data->level->collision.vertices.data() + start);
    m_vtx = end;

    if (m_vtx == data.lev_data->level->collision.vertices.size()) {
      m_done = true;
      return true;
    } else {
      return false;
    }
  }
  void reset() override {
    m_opengl_created = false;
    m_vtx = 0;
    m_done = false;
  }

 private:
  bool m_opengl_created = false;
  u32 m_vtx = 0;
  bool m_done = false;
};

class StallLoaderStage : public LoaderStage {
 public:
  StallLoaderStage() : LoaderStage("stall") {}
  bool run(Timer&, LoaderInput& /*data*/) override {
    m_count++;
    if (m_count > 10) {
      return true;
    }
    return false;
  }

  void reset() override { m_count = 0; }

 private:
  int m_count = 0;
};

#ifdef __vita__
namespace {
// vertices per piece of the Vita's hfrag at most (1.5 MB)
constexpr u32 kHfragPieceVerts = 131072;

/*!
 * Cuts the Vita's hfrag into pieces of runs of corners (LevelData::HfragPiece): vitaGL needs
 * each buffer in one piece of memory, and the desert's 12 MB vertex buffer found none once the
 * rail levels had come and gone (Vita3K then crashed on vitaGL's copy into the failed
 * allocation). Each corner draws its own range of vertices and indices, in corner order; its
 * indices are rebased on its piece's first vertex. A hfrag that isn't laid out that way is one
 * piece.
 */
void split_hfrag(tfrag3::Hfragment& hfrag,
                 std::vector<LevelData::HfragPiece>& pieces,
                 std::vector<u16>& corner_piece) {
  pieces.clear();
  corner_piece.assign(hfrag.corners.size(), 0);
  bool laid_out = true;
  for (size_t c = 0; c < hfrag.corners.size() && laid_out; c++) {
    const auto& corner = hfrag.corners[c];
    if (!corner.index_length) {
      corner_piece[c] = pieces.empty() ? 0 : pieces.size() - 1;
      continue;
    }
    u32 lo = UINT32_MAX, hi = 0;
    for (u32 i = corner.index_start; i < corner.index_start + corner.index_length; i++) {
      const u32 v = hfrag.indices.at(i);
      if (v != UINT32_MAX) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
    }
    if (lo == UINT32_MAX) {
      corner_piece[c] = pieces.empty() ? 0 : pieces.size() - 1;
      continue;
    }
    if (pieces.empty() || hi + 1 - pieces.back().first_vertex > kHfragPieceVerts) {
      auto& piece = pieces.emplace_back();
      piece.first_vertex = piece.end_vertex = lo;
      piece.first_index = piece.end_index = corner.index_start;
    }
    auto& piece = pieces.back();
    if (lo < piece.first_vertex || corner.index_start != piece.end_index) {
      laid_out = false;
      break;
    }
    piece.end_vertex = std::max(piece.end_vertex, hi + 1);
    piece.end_index = corner.index_start + corner.index_length;
    corner_piece[c] = pieces.size() - 1;
  }
  if (!laid_out || pieces.empty()) {
    lg::warn("[vita] loader: hfrag isn't laid out by corner, one piece");
    pieces.assign(1, {});
    pieces[0].end_vertex = hfrag.vita_vertex_count;
    pieces[0].end_index = hfrag.indices.size();
    corner_piece.assign(hfrag.corners.size(), 0);
    return;
  }
  for (size_t c = 0; c < hfrag.corners.size(); c++) {
    const auto& corner = hfrag.corners[c];
    const u32 base = pieces[corner_piece[c]].first_vertex;
    for (u32 i = corner.index_start; i < corner.index_start + corner.index_length; i++) {
      if (hfrag.indices[i] != UINT32_MAX) {
        hfrag.indices[i] -= base;
      }
    }
  }
}
}  // namespace
#endif

class HfragLoaderStage : public LoaderStage {
 public:
  HfragLoaderStage() : LoaderStage("hfrag") {}
  void reset() override {
    m_done = false;
    m_opengl = false;
    m_vtx_uploaded = false;
    m_idx = 0;
  }

  bool run(Timer&, LoaderInput& data) override {
    if (m_done) {
      return true;
    }

#ifdef __vita__
    // In pieces (split_hfrag): the buffers and indices first, then a piece's vertices each call,
    // from the vertices as loaded (tfrag3::Hfragment's vita_vertex_pieces)
    auto& hfrag = data.lev_data->level->hfrag;
    auto& pieces = data.lev_data->hfrag_pieces;
    if (!m_opengl) {
      data.lev_data->hfrag_vertices = 0;
      data.lev_data->hfrag_indices = 0;
      if (!hfrag.vita_vertex_count) {  // most levels have none
        pieces.clear();
        data.lev_data->hfrag_corner_piece.clear();
        m_done = true;
        return true;
      }
      split_hfrag(hfrag, pieces, data.lev_data->hfrag_corner_piece);
      for (auto& piece : pieces) {
        glGenBuffers(1, &piece.vertices);
        vita_buffer_data(GL_ARRAY_BUFFER, piece.vertices,
                         (size_t)(piece.end_vertex - piece.first_vertex) *
                             tfrag3::kHfragGpuVertexBytes,
                         nullptr, GL_STATIC_DRAW, "hfrag vertex");
        glGenBuffers(1, &piece.indices);
        vita_buffer_data(GL_ELEMENT_ARRAY_BUFFER, piece.indices,
                         (size_t)(piece.end_index - piece.first_index) * sizeof(u32),
                         hfrag.indices.data() + piece.first_index, GL_STATIC_DRAW, "hfrag index");
      }
      m_opengl = true;
      m_idx = 0;
      return false;
    }
    if (m_idx < pieces.size()) {
      const auto& piece = pieces[m_idx];
      if (piece.vertices) {
        constexpr u32 kPer = tfrag3::Hfragment::kHfragVitaPieceVertices;
        constexpr u32 kBytes = tfrag3::kHfragGpuVertexBytes;
        glBindBuffer(GL_ARRAY_BUFFER, piece.vertices);
        for (u32 v = piece.first_vertex; v < piece.end_vertex;) {
          const u32 off = v % kPer;
          const u32 n = std::min(piece.end_vertex - v, kPer - off);
          glBufferSubData(GL_ARRAY_BUFFER, (size_t)(v - piece.first_vertex) * kBytes,
                          (size_t)n * kBytes,
                          hfrag.vita_vertex_pieces.at(v / kPer).data() + (size_t)off * kBytes);
          v += n;
        }
      }
      m_idx++;
      return false;
    }
    std::vector<std::vector<u8>>().swap(hfrag.vita_vertex_pieces);
    m_done = true;
    return true;
#else
    if (!m_opengl) {
      glGenBuffers(1, &data.lev_data->hfrag_indices);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, data.lev_data->hfrag_indices);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                   data.lev_data->level->hfrag.indices.size() * sizeof(u32), nullptr,
                   GL_STATIC_DRAW);

      glGenBuffers(1, &data.lev_data->hfrag_vertices);
      glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->hfrag_vertices);
      glBufferData(GL_ARRAY_BUFFER,
                   data.lev_data->level->hfrag.vertices.size() * sizeof(tfrag3::HfragmentVertex),
                   nullptr, GL_STATIC_DRAW);
      m_opengl = true;
    }

    if (!m_vtx_uploaded) {
      u32 start = m_idx;
      m_idx = std::min(start + 32768, (u32)data.lev_data->level->hfrag.indices.size());
      glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->hfrag_indices);
      glBufferSubData(GL_ARRAY_BUFFER, start * sizeof(u32), (m_idx - start) * sizeof(u32),
                      data.lev_data->level->hfrag.indices.data() + start);
      if (m_idx != data.lev_data->level->hfrag.indices.size()) {
        return false;
      } else {
        m_idx = 0;
        m_vtx_uploaded = true;
      }
    }

    u32 start = m_idx;
    m_idx = std::min(start + 32768, (u32)data.lev_data->level->hfrag.vertices.size());
    glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->hfrag_vertices);
    glBufferSubData(GL_ARRAY_BUFFER, start * sizeof(tfrag3::HfragmentVertex),
                    (m_idx - start) * sizeof(tfrag3::HfragmentVertex),
                    data.lev_data->level->hfrag.vertices.data() + start);

    if (m_idx != data.lev_data->level->hfrag.vertices.size()) {
      return false;
    } else {
      m_done = true;
      return true;
    }
    return true;
#endif
  }

 private:
  bool m_done = false;
  bool m_opengl = false;
  bool m_vtx_uploaded = false;
  u32 m_idx = 0;
};

MercLoaderStage::MercLoaderStage() : LoaderStage("merc") {}
void MercLoaderStage::reset() {
  m_done = false;
  m_opengl = false;
  m_vtx_uploaded = false;
  m_idx = 0;
}

bool MercLoaderStage::run(Timer& /*timer*/, LoaderInput& data) {
  if (m_done) {
    return true;
  }

  if (!m_opengl) {
#ifdef __vita__
    lg::info("[vita] loader: {} merc: {:.1f} MB of vertices, {:.1f} MB of indices",
             data.lev_data->level->level_name,
             data.lev_data->level->merc_data.vertices.size() * sizeof(tfrag3::MercVertex) /
                 (1024. * 1024.),
             data.lev_data->level->merc_data.indices.size() * sizeof(u32) / (1024. * 1024.));
#endif
    glGenBuffers(1, &data.lev_data->merc_indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, data.lev_data->merc_indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 data.lev_data->level->merc_data.indices.size() * sizeof(u32), nullptr,
                 GL_STATIC_DRAW);

    glGenBuffers(1, &data.lev_data->merc_vertices);
    glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->merc_vertices);
    glBufferData(GL_ARRAY_BUFFER,
                 data.lev_data->level->merc_data.vertices.size() * sizeof(tfrag3::MercVertex),
                 nullptr, GL_STATIC_DRAW);
    m_opengl = true;
  }

  if (!m_vtx_uploaded) {
    u32 start = m_idx;
    m_idx = std::min(start + 32768, (u32)data.lev_data->level->merc_data.indices.size());
    glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->merc_indices);
    glBufferSubData(GL_ARRAY_BUFFER, start * sizeof(u32), (m_idx - start) * sizeof(u32),
                    data.lev_data->level->merc_data.indices.data() + start);
    if (m_idx != data.lev_data->level->merc_data.indices.size()) {
      return false;
    } else {
      m_idx = 0;
      m_vtx_uploaded = true;
    }
  }

  u32 start = m_idx;
  m_idx = std::min(start + 32768, (u32)data.lev_data->level->merc_data.vertices.size());
  glBindBuffer(GL_ARRAY_BUFFER, data.lev_data->merc_vertices);
  glBufferSubData(GL_ARRAY_BUFFER, start * sizeof(tfrag3::MercVertex),
                  (m_idx - start) * sizeof(tfrag3::MercVertex),
                  data.lev_data->level->merc_data.vertices.data() + start);

  if (m_idx != data.lev_data->level->merc_data.vertices.size()) {
    return false;
  } else {
    m_done = true;
    for (auto& model : data.lev_data->level->merc_data.models) {
      data.lev_data->merc_model_lookup[model.name] = &model;
      (*data.mercs)[model.name].push_back({&model, data.lev_data->load_id, data.lev_data});
    }
    return true;
  }
  return true;
}

std::vector<std::unique_ptr<LoaderStage>> make_loader_stages() {
  std::vector<std::unique_ptr<LoaderStage>> ret;
  ret.push_back(std::make_unique<TieLoadStage>());
  ret.push_back(std::make_unique<TextureLoaderStage>());
  ret.push_back(std::make_unique<TfragLoadStage>());
  ret.push_back(std::make_unique<ShrubLoadStage>());
  ret.push_back(std::make_unique<CollideLoaderStage>());
  ret.push_back(std::make_unique<MercLoaderStage>());
  ret.push_back(std::make_unique<HfragLoaderStage>());
  ret.push_back(std::make_unique<StallLoaderStage>());
  return ret;
}
