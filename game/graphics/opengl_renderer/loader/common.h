#pragma once

#include "common/common_types.h"
#include "common/custom_data/Tfrag3Data.h"
#include "common/util/Timer.h"

#include "game/graphics/gl.h"
#include "game/graphics/texture/TexturePool.h"

struct LevelData {
  std::unique_ptr<tfrag3::Level> level;
  std::vector<GLuint> textures;
  u64 load_id = UINT64_MAX;

  struct TieOpenGL {
    GLuint vertex_buffer;
    GLuint index_buffer;
    bool has_wind = false;
    GLuint wind_indices;
#ifdef __vita__
    // The Vita's tree in pieces (LoaderStages.cpp's split_tie_tree): piece i holds the tree's
    // vertices chunk_starts[i] to chunk_starts[i + 1] in chunk_buffers[i] (0 when vitaGL had no
    // memory for it), and draw_chunk[d] (wind_chunk[w]) is the piece of the tree's static draw d
    // (wind draw w). vertex_buffer and index_buffer are 0 there.
    std::vector<u32> chunk_starts;
    std::vector<GLuint> chunk_buffers;
    std::vector<u16> draw_chunk, wind_chunk;
    // the envmap tints of the tree's vertices (tfrag3::TieGpuVertex's tint index), as RGBA8
    std::vector<u32> tints;
#endif
  };
  std::array<std::vector<TieOpenGL>, tfrag3::TIE_GEOS> tie_data;
  std::array<std::vector<GLuint>, tfrag3::TIE_GEOS> tfrag_vertex_data;
  std::vector<GLuint> shrub_vertex_data;
#ifdef __vita__
  // The Vita's shrub trees, in pieces (LoaderStages.cpp): piece i holds the tree's vertices
  // starts[i] to starts[i + 1] in buffers[i] (0 when vitaGL had no memory for it).
  struct ShrubChunks {
    std::vector<u32> starts;
    std::vector<GLuint> buffers;
  };
  std::vector<ShrubChunks> shrub_chunks;  // shrub_vertex_data is all 0 there
  // and tfrag trees (split_tfrag_tree): draw_chunk[d] is the piece of the tree's draw d
  struct TfragChunks {
    std::vector<u32> starts;
    std::vector<GLuint> buffers;
    std::vector<u16> draw_chunk;
  };
  std::array<std::vector<TfragChunks>, tfrag3::TFRAG_GEOS> tfrag_chunks;  // tfrag_vertex_data: 0
#endif
  GLuint collide_vertices;

  GLuint merc_vertices;
  GLuint merc_indices;
  std::unordered_map<std::string, const tfrag3::MercModel*> merc_model_lookup;

  GLuint hfrag_vertices;
  GLuint hfrag_indices;
#ifdef __vita__
  // The Vita's hfrag in pieces (LoaderStages.cpp's split_hfrag): piece i holds the vertices and
  // indices of a run of corners, its indices counted from its first vertex, and corner c is in
  // piece hfrag_corner_piece[c]. hfrag_vertices and hfrag_indices are 0 there.
  struct HfragPiece {
    GLuint vertices = 0, indices = 0;  // 0 when vitaGL had no memory for it
    u32 first_vertex = 0, end_vertex = 0;
    u32 first_index = 0, end_index = 0;
  };
  std::vector<HfragPiece> hfrag_pieces;
  std::vector<u16> hfrag_corner_piece;
#endif

  int frames_since_last_used = 0;
};

struct MercRef {
  const tfrag3::MercModel* model = nullptr;
  u64 load_id = 0;
  const LevelData* level = nullptr;
  bool operator==(const MercRef& other) const {
    return model == other.model && load_id == other.load_id;
  }
};

struct LoaderInput {
  LevelData* lev_data;
  TexturePool* tex_pool;
  std::unordered_map<std::string, std::vector<MercRef>>* mercs;
};

class LoaderStage {
 public:
  LoaderStage(const std::string& name) : m_name(name) {}
  virtual bool run(Timer& timer, LoaderInput& data) = 0;
  virtual void reset() = 0;
  virtual ~LoaderStage() = default;
  const std::string& name() const { return m_name; }

 protected:
  std::string m_name;
};
