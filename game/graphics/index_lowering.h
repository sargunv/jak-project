#pragma once

/*!
 * @file index_lowering.h
 * Turns indexed strips, fans or triangles that use primitive restart (UINT32_MAX) into a plain
 * triangle list, for GPUs without primitive restart (sce_gxm on the PS Vita, see
 * vitagl_compat.cpp). No OpenGL here, so the desktop tests can check it.
 */

#include <cstddef>
#include <cstdint>
#include <vector>

namespace index_lowering {

constexpr uint32_t kRestart = UINT32_MAX;

// The OpenGL modes, without needing a GL header
constexpr int kTriangles = 0x0004;
constexpr int kTriangleStrip = 0x0005;
constexpr int kTriangleFan = 0x0006;

inline bool has_restart(const uint32_t* indices, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (indices[i] == kRestart) {
      return true;
    }
  }
  return false;
}

inline bool can_lower(int mode) {
  return mode == kTriangles || mode == kTriangleStrip || mode == kTriangleFan;
}

/*!
 * Appends the triangles that `mode` draws from `indices` with restarts to `out`, in the order and
 * winding OpenGL draws them, with the same last (provoking) vertex. Drops triangles with a
 * repeated index, which draw nothing. Returns the number of indices appended.
 */
inline size_t to_triangles(int mode,
                           const uint32_t* indices,
                           size_t count,
                           std::vector<uint32_t>* out) {
  const size_t start_size = out->size();
  auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
    if (a != b && b != c && a != c) {
      out->push_back(a);
      out->push_back(b);
      out->push_back(c);
    }
  };
  size_t seg = 0;
  while (seg < count) {
    size_t end = seg;
    while (end < count && indices[end] != kRestart) {
      end++;
    }
    const uint32_t* v = indices + seg;
    const size_t n = end - seg;
    switch (mode) {
      case kTriangleStrip:
        for (size_t i = 0; i + 2 < n; i++) {
          if (i & 1) {
            emit(v[i + 1], v[i], v[i + 2]);
          } else {
            emit(v[i], v[i + 1], v[i + 2]);
          }
        }
        break;
      case kTriangleFan:
        for (size_t i = 1; i + 1 < n; i++) {
          emit(v[0], v[i], v[i + 1]);
        }
        break;
      default:  // kTriangles
        for (size_t i = 0; i + 2 < n; i += 3) {
          emit(v[i], v[i + 1], v[i + 2]);
        }
        break;
    }
    seg = end + 1;
  }
  return out->size() - start_size;
}

}  // namespace index_lowering
