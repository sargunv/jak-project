#include "Shrub.h"

#ifdef __vita__
#include <algorithm>
#include <cmath>
#include <unordered_map>
#endif

#include "common/log/log.h"

#include "game/graphics/opengl_renderer/FrameCapture.h"
#ifdef __vita__
#include "game/vita/vita_platform.h"
#endif

Shrub::Shrub(const std::string& name, int my_id) : BucketRenderer(name, my_id) {
  m_color_result.resize(TIME_OF_DAY_COLOR_COUNT);
}

Shrub::~Shrub() {
  discard_tree_cache();
}

void Shrub::init_shaders(ShaderLibrary& shaders) {
  m_uniforms.decal = glGetUniformLocation(shaders[ShaderId::SHRUB].id(), "decal");
}

void Shrub::render(DmaFollower& dma, SharedRenderState* render_state, ScopedProfilerNode& prof) {
  if (!m_enabled) {
    while (dma.current_tag_offset() != render_state->next_bucket) {
      dma.read_and_advance();
    }
    return;
  }

  auto data0 = dma.read_and_advance();
  ASSERT(data0.vif1() == 0 || data0.vifcode1().kind == VifCode::Kind::NOP);
  ASSERT(data0.vif0() == 0 || data0.vifcode0().kind == VifCode::Kind::NOP ||
         data0.vifcode0().kind == VifCode::Kind::MARK);
  ASSERT(data0.size_bytes == 0);

  if (dma.current_tag().kind == DmaTag::Kind::CALL) {
    // renderer didn't run, let's just get out of here.
    for (int i = 0; i < 4; i++) {
      dma.read_and_advance();
    }
    ASSERT(dma.current_tag_offset() == render_state->next_bucket);
    return;
  }
  if (dma.current_tag_offset() == render_state->next_bucket) {
    return;
  }

  auto pc_port_data = dma.read_and_advance();
  ASSERT(pc_port_data.size_bytes == sizeof(TfragPcPortData));
  memcpy(&m_pc_port_data, pc_port_data.data, sizeof(TfragPcPortData));
  m_pc_port_data.level_name[11] = '\0';

  if (render_state->version >= GameVersion::Jak2) {
    // jak 2 proto visibility
    auto proto_mask_data = dma.read_and_advance();
    m_proto_vis_data = proto_mask_data.data;
    m_proto_vis_data_size = proto_mask_data.size_bytes;
  }

  while (dma.current_tag_offset() != render_state->next_bucket) {
    dma.read_and_advance();
  }

  TfragRenderSettings settings;
  settings.camera = m_pc_port_data.camera;

  settings.tree_idx = 0;

  update_render_state_from_pc_settings(render_state, m_pc_port_data);

  m_has_level = setup_for_level(m_pc_port_data.level_name, render_state);
  render_all_trees(settings, render_state, prof);
}

namespace {
//! The shrub shader's inputs, from the ShrubGpuVertex buffer bound to GL_ARRAY_BUFFER, in the bound
//! vertex array.
void set_up_shrub_attribs() {
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glEnableVertexAttribArray(2);
  glEnableVertexAttribArray(3);

  glVertexAttribPointer(0,                                          // location 0 in the shader
                        3,                                          // 3 values per vert
                        GL_FLOAT,                                   // floats
                        GL_FALSE,                                   // normalized
                        sizeof(tfrag3::ShrubGpuVertex),             // stride
                        (void*)offsetof(tfrag3::ShrubGpuVertex, x)  // offset (0)
  );

  glVertexAttribPointer(1,                                          // location 1 in the shader
                        2,                                          // 3 values per vert
                        GL_FLOAT,                                   // floats
                        GL_FALSE,                                   // normalized
                        sizeof(tfrag3::ShrubGpuVertex),             // stride
                        (void*)offsetof(tfrag3::ShrubGpuVertex, s)  // offset (0)
  );

  glVertexAttribPointer(2,                               // location 1 in the shader
                        3,                               // 4 color components
                        GL_UNSIGNED_BYTE,                // u8
                        GL_TRUE,                         // normalized (255 becomes 1)
                        sizeof(tfrag3::ShrubGpuVertex),  //
                        (void*)offsetof(tfrag3::ShrubGpuVertex, rgba_base)  //
  );

  glVertexAttribIPointer(3,                               // location 2 in the shader
                         1,                               // 1 values per vert
                         GL_UNSIGNED_SHORT,               // u16
                         sizeof(tfrag3::ShrubGpuVertex),  // stride
                         (void*)offsetof(tfrag3::ShrubGpuVertex, color_index)  // offset (0)
  );
}
}  // namespace

#ifdef __vita__
/*!
 * The Vita draws a tree from its pieces (LevelData::ShrubChunks): a vertex array per piece, and
 * each draw's strips sorted by piece, their indices made the piece's own, in vita_indices (drawn
 * from main memory, which vitagl_compat lowers at each draw). Each strip belongs to one instance
 * group, whose bounding sphere culls it (render_tree).
 */
void Shrub::set_up_vita_chunks(Tree& out,
                               const tfrag3::ShrubTree& tree,
                               const LevelData::ShrubChunks& chunks) {
  out.chunk_buffers = chunks.buffers;
  out.chunk_vaos.assign(chunks.buffers.size(), 0);
  for (size_t c = 0; c < chunks.buffers.size(); c++) {
    glGenVertexArrays(1, &out.chunk_vaos[c]);
    glBindVertexArray(out.chunk_vaos[c]);
    glBindBuffer(GL_ARRAY_BUFFER, chunks.buffers[c]);
    if (chunks.buffers[c]) {
      set_up_shrub_attribs();
    }
  }
  glBindVertexArray(0);

  std::vector<u32> indices;
  // its size at most (each strip and its restart, plus a restart a draw may lack at its end): grown
  // by doubling, it needed a block 1.5 times its size, which newlib's heap may not have by then
  indices.reserve(tree.indices.size() + tree.static_draws.size());
  std::vector<std::vector<u32>> per_chunk(chunks.buffers.size());
  out.segments.clear();
  out.draw_segments.clear();
  out.runs.clear();

  // instance groups: their first unpacked vertex, and bounding spheres (the matrix's translation,
  // and the farthest proto vertex scaled by the matrix's largest column)
  const auto& groups = tree.packed_vertices.instance_groups;
  std::vector<u32> group_starts;
  group_starts.reserve(groups.size());
  out.group_spheres.clear();
  out.group_spheres.reserve(groups.size());
  {
    std::unordered_map<u32, float> proto_radius;  // by the group's first proto vertex
    u32 at = 0;
    for (const auto& grp : groups) {
      group_starts.push_back(at);
      at += grp.end_vert - grp.start_vert;
      auto [it, made] = proto_radius.try_emplace(grp.start_vert, 0.f);
      if (made) {
        float r2 = 0;
        for (u32 v = grp.start_vert; v < grp.end_vert; v++) {
          const auto& pv = tree.packed_vertices.vertices[v];
          r2 = std::max(r2, pv.x * pv.x + pv.y * pv.y + pv.z * pv.z);
        }
        it->second = std::sqrt(r2);
      }
      const auto& mat = tree.packed_vertices.matrices[grp.matrix_idx];
      float scale = 0;
      for (int c = 0; c < 3; c++) {
        scale = std::max(scale, mat[c].xyz().length());
      }
      out.group_spheres.emplace_back(mat[3].x(), mat[3].y(), mat[3].z(), it->second * scale);
    }
  }
  out.group_visible.assign(groups.size(), 1);
  std::vector<std::vector<Tree::Run>> per_chunk_runs(chunks.buffers.size());

  for (const auto& draw : tree.static_draws) {
    for (auto& v : per_chunk) {
      v.clear();
    }
    for (auto& v : per_chunk_runs) {
      v.clear();
    }
    const u32* idx = tree.indices.data() + draw.first_index_index;
    u32 i = 0;
    while (i < draw.num_indices) {
      const u32 strip = i;
      u32 lo = UINT32_MAX;
      for (; i < draw.num_indices && idx[i] != UINT32_MAX; i++) {
        lo = std::min(lo, idx[i]);
      }
      if (lo != UINT32_MAX && !per_chunk.empty()) {
        const size_t c = std::upper_bound(chunks.starts.begin(), chunks.starts.end(), lo) -
                         chunks.starts.begin() - 1;
        const u32 base = chunks.starts[c];
        auto& dst = per_chunk[std::min(c, per_chunk.size() - 1)];
        auto& runs = per_chunk_runs[std::min(c, per_chunk.size() - 1)];
        const u32 group = group_starts.empty()
                              ? 0
                              : std::upper_bound(group_starts.begin(), group_starts.end(), lo) -
                                    group_starts.begin() - 1;
        const u32 run_first = dst.size();
        for (u32 k = strip; k < i; k++) {
          dst.push_back(idx[k] - base);
        }
        dst.push_back(UINT32_MAX);
        if (!runs.empty() && runs.back().group == group &&
            runs.back().first + runs.back().count == run_first) {
          runs.back().count += dst.size() - run_first;
        } else {
          runs.push_back({run_first, (u32)dst.size() - run_first, group});
        }
      }
      i++;  // the restart
    }
    out.draw_segments.emplace_back(out.segments.size(), 0);
    for (u32 c = 0; c < per_chunk.size(); c++) {
      if (!per_chunk[c].empty()) {
        out.segments.push_back({c, (u32)indices.size(), (u32)per_chunk[c].size(),
                                (u32)out.runs.size(), (u32)per_chunk_runs[c].size()});
        for (auto run : per_chunk_runs[c]) {
          run.first += indices.size();
          out.runs.push_back(run);
        }
        indices.insert(indices.end(), per_chunk[c].begin(), per_chunk[c].end());
        out.draw_segments.back().second++;
      }
    }
  }
  out.vita_indices = std::move(indices);
  lg::debug("[vita] shrub tree: {} indices, {} segments, {} runs of {} instance groups",
            out.vita_indices.size(), out.segments.size(), out.runs.size(), groups.size());
}
#endif

void Shrub::update_load(const LevelData* loader_data) {
#ifdef __vita__
  // the level's draws live as long as the level: in the level heap, not among newlib's blocks
  vita::LevelAllocations level_allocations;
#endif
  const tfrag3::Level* lev_data = loader_data->level.get();
  // We changed level!
  discard_tree_cache();
  m_trees.resize(lev_data->shrub_trees.size());

  size_t max_draws = 0;
  u32 time_of_day_count = 0;
  size_t max_num_grps = 0;
  size_t max_inds = 0;

  for (u32 l_tree = 0; l_tree < lev_data->shrub_trees.size(); l_tree++) {
    size_t num_grps = 0;

    const auto& tree = lev_data->shrub_trees[l_tree];
    max_draws = std::max(tree.static_draws.size(), max_draws);
    for (auto& draw : tree.static_draws) {
      (void)draw;
      // num_grps += draw.vis_groups.size(); TODO
      max_num_grps += 1;
    }
    max_num_grps = std::max(max_num_grps, num_grps);

    time_of_day_count = std::max(tree.time_of_day_colors.color_count, time_of_day_count);
    max_inds = std::max(tree.indices.size(), max_inds);
    u32 verts = tree.unpacked.vertices.size();
    glGenVertexArrays(1, &m_trees[l_tree].vao);
    glBindVertexArray(m_trees[l_tree].vao);
    m_trees[l_tree].vertex_buffer = loader_data->shrub_vertex_data[l_tree];
    m_trees[l_tree].vert_count = verts;
    m_trees[l_tree].draws = &tree.static_draws;
    m_trees[l_tree].proto_vis_mask.clear();
    m_trees[l_tree].proto_vis_mask.resize(tree.proto_names.size(), true);
    m_trees[l_tree].proto_name_to_idx.clear();
    size_t i = 0;
    for (auto& name : tree.proto_names) {
      m_trees[l_tree].proto_name_to_idx[name].push_back(i++);
    }
    m_trees[l_tree].colors = &tree.time_of_day_colors;
    m_trees[l_tree].index_data = tree.indices.data();
    glBindBuffer(GL_ARRAY_BUFFER, m_trees[l_tree].vertex_buffer);
    set_up_shrub_attribs();

    glGenBuffers(1, &m_trees[l_tree].single_draw_index_buffer);
    glGenBuffers(1, &m_trees[l_tree].index_buffer);
#ifdef __vita__
    set_up_vita_chunks(m_trees[l_tree], tree, loader_data->shrub_chunks.at(l_tree));
#endif
    glBindVertexArray(m_trees[l_tree].vao);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_trees[l_tree].index_buffer);
#ifndef __vita__  // the Vita draws from its own index list (set_up_vita_chunks)
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, tree.indices.size() * sizeof(u32), tree.indices.data(),
                 GL_STATIC_DRAW);
#endif

    glActiveTexture(GL_TEXTURE10);
    glGenTextures(1, &m_trees[l_tree].time_of_day_texture);
    glBindTexture(GL_TEXTURE_1D, m_trees[l_tree].time_of_day_texture);
    glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA, TIME_OF_DAY_COLOR_COUNT, 0, GL_RGBA,
                 GL_UNSIGNED_INT_8_8_8_8, nullptr);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    glBindVertexArray(0);
  }

  m_cache.multidraw_offset_per_stripdraw.resize(max_draws);
  m_cache.multidraw_count_buffer.resize(max_num_grps);
  m_cache.multidraw_index_offset_buffer.resize(max_num_grps);
  m_cache.draw_idx_temp.resize(max_draws);
#ifndef __vita__  // the Vita draws from its own index list (set_up_vita_chunks)
  m_cache.index_temp.resize(max_inds);
#else
  (void)max_inds;
#endif
  ASSERT(time_of_day_count <= TIME_OF_DAY_COLOR_COUNT);
}

bool Shrub::setup_for_level(const std::string& level, SharedRenderState* render_state) {
  // make sure we have the level data.
  Timer tfrag3_setup_timer;
  auto lev_data = render_state->loader->get_tfrag3_level(level);
  if (lev_data && render_state->capture) {
    render_state->capture->note_level(level);
  }

  if (!lev_data) {
    // not loaded
    m_has_level = false;
    m_textures = nullptr;
    m_level_name = "";
    discard_tree_cache();
    return false;
  }

  if (m_has_level && lev_data->load_id != m_load_id) {
    m_has_level = false;
    m_textures = nullptr;
    m_level_name = "";
    discard_tree_cache();
    return setup_for_level(level, render_state);
  }

  m_textures = &lev_data->textures;
  m_load_id = lev_data->load_id;

  if (m_level_name != level) {
    update_load(lev_data);
    m_has_level = true;
    m_level_name = level;
  } else {
    m_has_level = true;
  }

  if (tfrag3_setup_timer.getMs() > 5) {
    lg::info("Shrub setup: {:.1f}ms", tfrag3_setup_timer.getMs());
  }

  return m_has_level;
}

void Shrub::discard_tree_cache() {
  for (auto& tree : m_trees) {
    glBindTexture(GL_TEXTURE_1D, tree.time_of_day_texture);
    glDeleteTextures(1, &tree.time_of_day_texture);
    glDeleteBuffers(1, &tree.index_buffer);
    glDeleteBuffers(1, &tree.single_draw_index_buffer);
    glDeleteVertexArrays(1, &tree.vao);
#ifdef __vita__
    for (auto& vao : tree.chunk_vaos) {
      glDeleteVertexArrays(1, &vao);
    }
#endif
  }

  m_trees.clear();
}

void Shrub::render_all_trees(const TfragRenderSettings& settings,
                             SharedRenderState* render_state,
                             ScopedProfilerNode& prof) {
  for (u32 i = 0; i < m_trees.size(); i++) {
    render_tree(i, settings, render_state, prof);
  }
}

namespace {
void update_vis_mask(std::vector<bool>& vis_mask,
                     const u8* data,
                     u32 data_size,
                     const std::unordered_map<std::string, std::vector<u32>>& name_to_idx) {
  char name_buffer[256];  // ??

  for (u32 i = 0; i < vis_mask.size(); i++) {
    vis_mask[i] = true;
  }

  const u8* end = data + data_size;
  while (true) {
    int name_idx = 0;
    while (*data) {
      name_buffer[name_idx++] = *data;
      data++;
    }
    if (name_idx) {
      ASSERT(name_idx < 254);
      name_buffer[name_idx] = '\0';
      const auto& it = name_to_idx.find(name_buffer);
      if (it != name_to_idx.end()) {
        for (auto x : name_to_idx.at(name_buffer)) {
          vis_mask[x] = 0;
        }
      }
    }

    while (*data == 0) {
      if (data >= end) {
        return;
      }
      data++;
    }
  }
}
}  // namespace

void Shrub::render_tree(int idx,
                        const TfragRenderSettings& settings,
                        SharedRenderState* render_state,
                        ScopedProfilerNode& prof) {
  Timer tree_timer;
  auto& tree = m_trees.at(idx);
  tree.perf.draws = 0;
  tree.perf.wind_draws = 0;
  if (!m_has_level) {
    return;
  }

  if (m_color_result.size() < tree.colors->color_count) {
    m_color_result.resize(tree.colors->color_count);
  }

  Timer interp_timer;
  interp_time_of_day(settings.camera.itimes, *tree.colors, m_color_result.data());
  tree.perf.tod_time.add(interp_timer.getSeconds());

  Timer setup_timer;
  glActiveTexture(GL_TEXTURE10);
  glBindTexture(GL_TEXTURE_1D, tree.time_of_day_texture);
  glTexSubImage1D(GL_TEXTURE_1D, 0, 0, tree.colors->color_count, GL_RGBA,
                  GL_UNSIGNED_INT_8_8_8_8_REV, m_color_result.data());

  first_tfrag_draw_setup(settings.camera, render_state, ShaderId::SHRUB);

  glBindVertexArray(tree.vao);
  glBindBuffer(GL_ARRAY_BUFFER, tree.vertex_buffer);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,
               render_state->no_multidraw ? tree.single_draw_index_buffer : tree.index_buffer);
  glActiveTexture(GL_TEXTURE0);
  glEnable(GL_PRIMITIVE_RESTART);
  glPrimitiveRestartIndex(UINT32_MAX);
  if (m_proto_vis_data) {
    update_vis_mask(tree.proto_vis_mask, m_proto_vis_data, m_proto_vis_data_size,
                    tree.proto_name_to_idx);
  }
  tree.perf.tod_time.add(setup_timer.getSeconds());

  int last_texture = -1;
#ifdef __vita__
  int bound_chunk = -1;
#endif

  tree.perf.cull_time.add(0);
  Timer index_timer;
#ifdef __vita__
  // the index list was made at load (set_up_vita_chunks); the instance groups in view
  for (size_t g = 0; g < tree.group_spheres.size(); g++) {
    tree.group_visible[g] = sphere_in_view_ref(tree.group_spheres[g], settings.camera.planes);
  }
  if (false) {
#else
  if (render_state->no_multidraw) {
#endif
    u32 idx_buffer_size = make_all_visible_index_list(
        m_cache.draw_idx_temp.data(), m_cache.index_temp.data(), *tree.draws, tree.index_data);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx_buffer_size * sizeof(u32), m_cache.index_temp.data(),
                 GL_STREAM_DRAW);
  } else {
    make_all_visible_multidraws(m_cache.multidraw_offset_per_stripdraw.data(),
                                m_cache.multidraw_count_buffer.data(),
                                m_cache.multidraw_index_offset_buffer.data(), *tree.draws);
  }

  tree.perf.index_time.add(index_timer.getSeconds());

  Timer draw_timer;

  for (size_t draw_idx = 0; draw_idx < tree.draws->size(); draw_idx++) {
    const auto& draw = tree.draws->operator[](draw_idx);
    if (!tree.proto_vis_mask.at(draw.proto_idx)) {
      continue;
    }
    const auto& multidraw_indices = m_cache.multidraw_offset_per_stripdraw[draw_idx];
    const auto& singledraw_indices = m_cache.draw_idx_temp[draw_idx];

#ifdef __vita__
    if (tree.draw_segments.at(draw_idx).second == 0) {
      continue;
    }
    // each piece of the tree this draw uses (set_up_vita_chunks)
    auto draw_vita = [&]() {
      const auto [first, count] = tree.draw_segments[draw_idx];
      for (u32 s = first; s < first + count; s++) {
        const auto& seg = tree.segments[s];
        if (!tree.chunk_buffers[seg.chunk]) {
          continue;  // vitaGL had no memory for it
        }
        if ((int)seg.chunk != bound_chunk) {
          glBindVertexArray(tree.chunk_vaos[seg.chunk]);
          glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);  // client indices
          bound_chunk = seg.chunk;
        }
        u32 in_view = 0;
        for (u32 r = seg.first_run; r < seg.first_run + seg.runs; r++) {
          in_view += tree.group_visible[tree.runs[r].group];
        }
        if (in_view == seg.runs) {
          glDrawElements(GL_TRIANGLE_STRIP, seg.count, GL_UNSIGNED_INT,
                         tree.vita_indices.data() + seg.first);
        } else if (in_view) {
          m_vita_visible.clear();
          for (u32 r = seg.first_run; r < seg.first_run + seg.runs; r++) {
            const auto& run = tree.runs[r];
            if (tree.group_visible[run.group]) {
              m_vita_visible.insert(m_vita_visible.end(), tree.vita_indices.begin() + run.first,
                                    tree.vita_indices.begin() + run.first + run.count);
            }
          }
          glDrawElements(GL_TRIANGLE_STRIP, m_vita_visible.size(), GL_UNSIGNED_INT,
                         m_vita_visible.data());
        }
      }
    };
#else
    if (render_state->no_multidraw) {
      if (singledraw_indices.second == 0) {
        continue;
      }
    } else {
      if (multidraw_indices.second == 0) {
        continue;
      }
    }
#endif

    if ((int)draw.tree_tex_id != last_texture) {
      glBindTexture(GL_TEXTURE_2D, m_textures->at(draw.tree_tex_id));
      last_texture = draw.tree_tex_id;
    }

    glUniform1i(m_uniforms.decal, draw.mode.get_decal() ? 1 : 0);

    auto double_draw = setup_tfrag_shader(render_state, draw.mode, ShaderId::SHRUB);

    prof.add_draw_call();
    prof.add_tri(draw.num_triangles);

    tree.perf.draws++;

#ifdef __vita__
    // only this: the desktop's draws below would draw the tree's index list as if unsorted
    draw_vita();
#else
    if (render_state->no_multidraw) {
      glDrawElements(GL_TRIANGLE_STRIP, singledraw_indices.second, GL_UNSIGNED_INT,
                     (void*)(singledraw_indices.first * sizeof(u32)));
    } else {
      glMultiDrawElements(GL_TRIANGLE_STRIP,
                          &m_cache.multidraw_count_buffer[multidraw_indices.first], GL_UNSIGNED_INT,
                          &m_cache.multidraw_index_offset_buffer[multidraw_indices.first],
                          multidraw_indices.second);
    }
#endif

    switch (double_draw.kind) {
      case DoubleDrawKind::NONE:
        break;
      case DoubleDrawKind::AFAIL_NO_DEPTH_WRITE:
        tree.perf.draws++;
        prof.add_draw_call();
        glUniform1f(glGetUniformLocation(render_state->shaders[ShaderId::SHRUB].id(), "alpha_min"),
                    -10.f);
        glUniform1f(glGetUniformLocation(render_state->shaders[ShaderId::SHRUB].id(), "alpha_max"),
                    double_draw.aref_second);
        glDepthMask(GL_FALSE);
#ifdef __vita__
        draw_vita();
#else
        if (render_state->no_multidraw) {
          glDrawElements(GL_TRIANGLE_STRIP, singledraw_indices.second, GL_UNSIGNED_INT,
                         (void*)(singledraw_indices.first * sizeof(u32)));
        } else {
          glMultiDrawElements(
              GL_TRIANGLE_STRIP, &m_cache.multidraw_count_buffer[multidraw_indices.first],
              GL_UNSIGNED_INT, &m_cache.multidraw_index_offset_buffer[multidraw_indices.first],
              multidraw_indices.second);
        }
#endif
        break;
      default:
        ASSERT(false);
    }
  }

  glBindVertexArray(0);
  tree.perf.draw_time.add(draw_timer.getSeconds());
  tree.perf.tree_time.add(tree_timer.getSeconds());
}

void Shrub::draw_debug_window() {}
