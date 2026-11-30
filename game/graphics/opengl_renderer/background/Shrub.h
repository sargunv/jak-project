#pragma once

#include <optional>

#include "common/util/FilteredValue.h"

#include "game/graphics/gfx.h"
#include "game/graphics/opengl_renderer/BucketRenderer.h"
#include "game/graphics/opengl_renderer/background/background_common.h"
#include "game/graphics/pipelines/opengl.h"

class Shrub : public BucketRenderer {
 public:
  Shrub(const std::string& name, int my_id);
  ~Shrub();
  void init_shaders(ShaderLibrary& shaders) override;

  bool setup_for_level(const std::string& level, SharedRenderState* render_state);
  void render_all_trees(const TfragRenderSettings& settings,
                        SharedRenderState* render_state,
                        ScopedProfilerNode& prof);
  void render_tree(int idx,
                   const TfragRenderSettings& settings,
                   SharedRenderState* render_state,
                   ScopedProfilerNode& prof);
  void render(DmaFollower& dma, SharedRenderState* render_state, ScopedProfilerNode& prof) override;
  void draw_debug_window() override;

 private:
  void update_load(const LevelData* loader_data);
  void discard_tree_cache();

  struct Tree {
    GLuint vertex_buffer;
    GLuint index_buffer;
    GLuint single_draw_index_buffer;
    GLuint time_of_day_texture;
    GLuint vao;
    u32 vert_count;
    const std::vector<tfrag3::ShrubDraw>* draws = nullptr;
    const std::vector<tfrag3::TieWindInstance>* instance_info = nullptr;
    const tfrag3::PackedTimeOfDay* colors = nullptr;
    const u32* index_data = nullptr;
    std::vector<bool> proto_vis_mask;
    std::unordered_map<std::string, std::vector<u32>> proto_name_to_idx;
#ifdef __vita__
    // The tree's vertices in pieces (LevelData::ShrubChunks), a vertex array each. The indices,
    // made once at load into vita_indices (drawn as client memory, which vitagl_compat lowers at
    // each draw), are each piece's own; a draw is one segment of them per piece it uses.
    struct Segment {
      u32 chunk, first, count;
      u32 first_run, runs;  // its strips, in runs of one instance group each
    };
    // strips of one instance group (PackedShrubVertices::InstanceGroup), in vita_indices
    struct Run {
      u32 first, count, group;
    };
    std::vector<GLuint> chunk_buffers, chunk_vaos;
    std::vector<Segment> segments;
    std::vector<std::pair<u32, u32>> draw_segments;  // per draw: first segment, how many
    std::vector<u32> vita_indices;
    std::vector<Run> runs;
    // Each instance group's bounding sphere, and whether it's in view this frame: the Vita draws
    // only the strips of groups in view. The desktop draws every shrub of the level each frame;
    // at Boggy Billy's or Klaww's that's 1.6 million vertices, which Vita3K copies (370 MB a
    // frame) past its vertex ring, skipping draws, and a Vita's GPU would transform.
    std::vector<math::Vector4f> group_spheres;
    std::vector<u8> group_visible;
#endif

    struct {
      u32 draws = 0;
      u32 wind_draws = 0;
      Filtered<float> cull_time;
      Filtered<float> index_time;
      Filtered<float> tod_time;
      Filtered<float> setup_time;
      Filtered<float> draw_time;
      Filtered<float> tree_time;
    } perf;
  };

#ifdef __vita__
  void set_up_vita_chunks(Tree& out,
                          const tfrag3::ShrubTree& tree,
                          const LevelData::ShrubChunks& chunks);
#endif

  struct {
    GLuint decal;
  } m_uniforms;

  std::vector<Tree> m_trees;
  std::string m_level_name;
  const std::vector<GLuint>* m_textures;
  u64 m_load_id = -1;

  std::vector<math::Vector<u8, 4>> m_color_result;

  static constexpr int TIME_OF_DAY_COLOR_COUNT = 8192;
  bool m_has_level = false;

  struct Cache {
    std::vector<std::pair<int, int>> draw_idx_temp;
    std::vector<u32> index_temp;
    std::vector<std::pair<int, int>> multidraw_offset_per_stripdraw;
    std::vector<GLsizei> multidraw_count_buffer;
    std::vector<void*> multidraw_index_offset_buffer;
  } m_cache;
#ifdef __vita__
  std::vector<u32> m_vita_visible;  // a segment's indices of the groups in view
#endif
  TfragPcPortData m_pc_port_data;
  const u8* m_proto_vis_data = nullptr;
  int m_proto_vis_data_size = 0;
};
