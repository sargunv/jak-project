// ShrubTree's and TieTree's unpack_range (the PS Vita's piece-at-a-time unpack,
// game/graphics/opengl_renderer/loader/LoaderStages.cpp) give the same vertices as their unpack,
// for any range, and TieTree::unpack_indices the same indices.

#include <cstring>

#include "common/custom_data/Tfrag3Data.h"

#include "gtest/gtest.h"

namespace {
tfrag3::ShrubTree make_tree() {
  tfrag3::ShrubTree tree;
  auto& pv = tree.packed_vertices;
  for (int v = 0; v < 10; v++) {
    pv.vertices.push_back(
        {1.f * v, 2.f * v, -1.f * v, 0.1f * v, 0.2f * v, {(u8)v, (u8)(2 * v), (u8)(3 * v)}});
  }
  for (int m = 0; m < 3; m++) {
    std::array<math::Vector4f, 4> mat;
    for (int c = 0; c < 4; c++) {
      mat[c] = math::Vector4f(1.f + m + c, 0.5f * c, -2.f * m, c == 3 ? 1.f : 0.f);
    }
    pv.matrices.push_back(mat);
  }
  // groups reuse and overlap the same proto vertices with different matrices, as instances do
  pv.instance_groups = {{0, 0, 4, 7}, {1, 2, 9, 8}, {2, 0, 10, 9}, {0, 5, 6, 10}};
  pv.total_vertex_count = 4 + 7 + 10 + 1;
  return tree;
}
}  // namespace

TEST(ShrubUnpack, RangesMatchUnpack) {
  auto tree = make_tree();
  tree.unpack();
  const auto& all = tree.unpacked.vertices;
  const u32 n = tree.packed_vertices.total_vertex_count;
  ASSERT_EQ(all.size(), n);
  for (u32 first = 0; first <= n; first++) {
    for (u32 end = first; end <= n; end++) {
      std::vector<tfrag3::ShrubGpuVertex> piece(end - first);
      tree.unpack_range(first, end, piece.data());
      for (u32 v = first; v < end; v++) {
        const auto& a = all[v];
        const auto& b = piece[v - first];
        EXPECT_EQ(a.x, b.x);
        EXPECT_EQ(a.y, b.y);
        EXPECT_EQ(a.z, b.z);
        EXPECT_EQ(a.s, b.s);
        EXPECT_EQ(a.t, b.t);
        EXPECT_EQ(a.color_index, b.color_index);
        EXPECT_EQ(0, memcmp(a.rgba_base, b.rgba_base, 3));
      }
    }
  }
}

TEST(TieUnpack, RangesMatchUnpack) {
  tfrag3::TieTree tree;
  auto& pv = tree.packed_vertices;
  for (int v = 0; v < 12; v++) {
    tfrag3::PackedTieVertices::Vertex vtx;
    vtx.x = 1.5f * v;
    vtx.y = -0.25f * v;
    vtx.z = 3.f + v;
    vtx.s = 0.1f * v;
    vtx.t = 0.3f * v;
    vtx.nx = (s8)(10 * v - 50);
    vtx.ny = (s8)(60 - 7 * v);
    vtx.nz = (s8)(3 * v);
    vtx.r = (u8)v;
    vtx.g = (u8)(2 * v);
    vtx.b = (u8)(3 * v);
    vtx.a = (u8)(4 * v);
    pv.vertices.push_back(vtx);
  }
  for (int m = 0; m < 2; m++) {
    std::array<math::Vector4f, 4> mat;
    for (int c = 0; c < 4; c++) {
      mat[c] = math::Vector4f(1.f + m + c, 0.5f * c - m, -2.f * m + 0.25f * c, c == 3 ? 1.f : 0.f);
    }
    pv.matrices.push_back(mat);
  }
  // no matrix, a matrix with normals, one without, and the same protos again
  pv.matrix_groups = {{-1, 0, 4, false}, {0, 2, 9, true}, {1, 0, 12, false}, {1, 5, 8, true}};
  for (u32 i = 0; i < 4 + 7 + 12 + 3; i++) {
    pv.color_indices.push_back((u16)(100 + i));
  }
  tfrag3::StripDraw draw;
  draw.runs.push_back({3, 4});
  draw.plain_indices = {1, 2, UINT32_MAX};
  tree.static_draws.push_back(draw);

  tfrag3::TieTree indices_only = tree;
  tree.unpack();
  indices_only.unpack_indices();
  EXPECT_EQ(tree.unpacked.indices, indices_only.unpacked.indices);
  EXPECT_EQ(tree.static_draws[0].unpacked.idx_of_first_idx_in_full_buffer,
            indices_only.static_draws[0].unpacked.idx_of_first_idx_in_full_buffer);

  const auto& all = tree.unpacked.vertices;
  const u32 n = all.size();
  ASSERT_EQ(n, pv.color_indices.size());
  for (u32 first = 0; first <= n; first++) {
    for (u32 end = first; end <= n; end++) {
      std::vector<tfrag3::PreloadedVertex> piece(end - first);
      tree.unpack_range(first, end, piece.data());
      for (u32 v = first; v < end; v++) {
        const auto& a = all[v];
        const auto& b = piece[v - first];
        EXPECT_TRUE(a == b) << "vertex " << v << " of [" << first << ", " << end << ")";
        EXPECT_EQ(a.nor, b.nor);
        EXPECT_EQ(a.r, b.r);
        EXPECT_EQ(a.g, b.g);
        EXPECT_EQ(a.b, b.b);
        EXPECT_EQ(a.a, b.a);
      }
    }
  }
}
