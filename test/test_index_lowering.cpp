// index_lowering.h: strips, fans and triangles with primitive restart as triangle lists (Vita).
#include <vector>

#include "game/graphics/index_lowering.h"
#include "gtest/gtest.h"

using namespace index_lowering;

namespace {
std::vector<uint32_t> lower(int mode, const std::vector<uint32_t>& in) {
  std::vector<uint32_t> out;
  EXPECT_EQ(to_triangles(mode, in.data(), in.size(), &out), out.size());
  return out;
}
}  // namespace

TEST(IndexLowering, StripKeepsWindingAcrossRestarts) {
  const std::vector<uint32_t> in = {0, 1, 2, 3, kRestart, 4, 5, 6};
  EXPECT_TRUE(has_restart(in.data(), in.size()));
  EXPECT_EQ(lower(kTriangleStrip, in), (std::vector<uint32_t>{0, 1, 2, 2, 1, 3, 4, 5, 6}));
}

TEST(IndexLowering, StripDropsDegenerateTriangles) {
  // the parity of the triangles after a degenerate one is kept
  const std::vector<uint32_t> in = {0, 1, 2, 2, 3, 4};
  EXPECT_EQ(lower(kTriangleStrip, in), (std::vector<uint32_t>{0, 1, 2, 3, 2, 4}));
}

TEST(IndexLowering, ShortSegmentsDrawNothing) {
  const std::vector<uint32_t> in = {kRestart, 0, 1, kRestart, kRestart, 2};
  EXPECT_TRUE(lower(kTriangleStrip, in).empty());
}

TEST(IndexLowering, Fan) {
  const std::vector<uint32_t> in = {0, 1, 2, 3, kRestart, 4, 5, 6};
  EXPECT_EQ(lower(kTriangleFan, in), (std::vector<uint32_t>{0, 1, 2, 0, 2, 3, 4, 5, 6}));
}

TEST(IndexLowering, TrianglesRestartTheirCount) {
  const std::vector<uint32_t> in = {0, 1, 2, 3, kRestart, 4, 5, 6};
  EXPECT_EQ(lower(kTriangles, in), (std::vector<uint32_t>{0, 1, 2, 4, 5, 6}));
  const std::vector<uint32_t> none = {0, 1, 2};
  EXPECT_FALSE(has_restart(none.data(), none.size()));
}

TEST(IndexLowering, U16BatchesRebaseAndSplit) {
  const std::vector<uint32_t> tris = {100000, 100001, 100002, 100003, 100004, 100005,
                                      200000, 200001, 200002, 0,      70000,  70001};
  std::vector<uint16_t> out;
  std::vector<Batch> batches;
  to_u16_batches(tris.data(), tris.size(), &out, &batches);
  ASSERT_EQ(batches.size(), 2u);
  EXPECT_EQ(batches[0].first, 0u);
  EXPECT_EQ(batches[0].count, 6u);
  EXPECT_EQ(batches[0].base, 100000u);
  EXPECT_EQ(batches[1].first, 6u);
  EXPECT_EQ(batches[1].count, 3u);
  EXPECT_EQ(batches[1].base, 200000u);
  // the last triangle spans 70001 vertices and is dropped
  EXPECT_EQ(out, (std::vector<uint16_t>{0, 1, 2, 3, 4, 5, 0, 1, 2}));
}

TEST(IndexLowering, U16BatchesSpanLimit) {
  // a batch spans at most max_span + 1 vertices, so a copy of its vertices stays small
  const std::vector<uint32_t> tris = {0, 1, 2, 1000, 1001, 1002, 1030, 1031, 1032};
  std::vector<uint16_t> out;
  std::vector<Batch> batches;
  to_u16_batches(tris.data(), tris.size(), &out, &batches, 1023);
  ASSERT_EQ(batches.size(), 2u);
  EXPECT_EQ(batches[0].base, 0u);
  EXPECT_EQ(batches[0].span, 1002u);
  EXPECT_EQ(batches[1].base, 1030u);
  EXPECT_EQ(batches[1].span, 2u);
  EXPECT_EQ(out, (std::vector<uint16_t>{0, 1, 2, 1000, 1001, 1002, 0, 1, 2}));
}
