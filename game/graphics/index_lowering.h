#pragma once

/*!
 * @file index_lowering.h
 * Turns indexed strips, fans or triangles that use primitive restart (UINT32_MAX) into a plain
 * triangle list, for GPUs without primitive restart, and splits triangle lists into batches with
 * 16-bit indices (sce_gxm on the PS Vita, see vitagl_compat.cpp). No OpenGL here, so the desktop
 * tests can check it.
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

// Part of a triangle list whose indices, less `base`, fit in 16 bits.
struct Batch {
  size_t first;   // first index in the 16-bit list
  size_t count;   // indices
  uint32_t base;  // the vertex that index 0 names
  uint32_t span;  // the highest index in it (so it names span + 1 vertices from base)
};

/*!
 * Splits a triangle list into batches in order, each with its indices less its base in 16 bits,
 * and appends them to `out` and `batches`. A batch names at most max_span + 1 vertices (65536 by
 * default); a triangle whose own indices span more is dropped.
 */
inline void to_u16_batches(const uint32_t* tris,
                           size_t count,
                           std::vector<uint16_t>* out,
                           std::vector<Batch>* batches,
                           uint32_t max_span = 0xFFFF) {
  size_t i = 0;
  while (i + 2 < count) {
    const size_t start = i;
    uint32_t lo = UINT32_MAX, hi = 0;
    while (i + 2 < count) {
      uint32_t tlo = lo, thi = hi;
      for (size_t k = 0; k < 3; k++) {
        tlo = tris[i + k] < tlo ? tris[i + k] : tlo;
        thi = tris[i + k] > thi ? tris[i + k] : thi;
      }
      if (thi - tlo > max_span) {
        break;
      }
      lo = tlo;
      hi = thi;
      i += 3;
    }
    if (i == start) {
      // one triangle spanning more than 65536 vertices: no batch holds it, drop it
      i += 3;
      continue;
    }
    batches->push_back({out->size(), i - start, lo, hi - lo});
    for (size_t k = start; k < i; k++) {
      out->push_back((uint16_t)(tris[k] - lo));
    }
  }
}

}  // namespace index_lowering
