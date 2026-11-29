/*!
 * @file vitagl_compat.cpp
 * The parts of vitagl_compat.h that keep state: primitive restart for indexed draws.
 *
 * sce_gxm has no primitive restart, and the renderers mark the ends of strips and fans with
 * UINT32_MAX. Handed to sce_gxm, that index reads far outside the vertex buffer (Vita3K crashes
 * copying the vertices it names). So each draw whose indices contain a restart is drawn as a
 * triangle list instead (index_lowering.h):
 * - indices in a buffer uploaded once (GL_STATIC_DRAW) are lowered once per draw range, into a
 *   buffer of their own that later draws of the same range reuse;
 * - indices uploaded every frame (GL_STREAM_DRAW, GL_DYNAMIC_DRAW, glBufferSubData) are lowered
 *   at each draw and handed to vitaGL as client memory, which it copies.
 */

#ifdef __vita__

#include <cstdio>
#include <unordered_map>
#include <vector>
#include <vitaGL.h>

#include "game/graphics/index_lowering.h"

// vitaGL's name for a buffer is a pointer to its vbo struct (source/shared.h), whose first member
// is the data. Reading the indices from there needs no copy of every index buffer.
struct og_vitagl_vbo_head {
  void* ptr;
  int32_t size;
};

namespace {

struct BufferInfo {
  uint32_t generation = 0;
  bool dynamic = false;
};

struct RangeKey {
  GLuint buffer;
  uintptr_t offset;
  GLsizei count;
  GLenum mode;
  bool operator==(const RangeKey& o) const {
    return buffer == o.buffer && offset == o.offset && count == o.count && mode == o.mode;
  }
};

struct RangeKeyHash {
  size_t operator()(const RangeKey& k) const {
    size_t h = std::hash<uintptr_t>()(k.buffer);
    h = h * 31 + std::hash<uintptr_t>()(k.offset);
    h = h * 31 + std::hash<int>()(k.count);
    return h * 31 + std::hash<int>()(k.mode);
  }
};

struct LoweredRange {
  uint32_t generation;
  GLuint buffer;  // 0 when the range has no restart and draws as it is
  GLsizei count;  // indices in `buffer`
};

std::unordered_map<GLuint, BufferInfo> g_buffers;
std::unordered_map<RangeKey, LoweredRange, RangeKeyHash> g_lowered;
size_t g_lowered_indices = 0;
// Past this many lowered indices kept in buffers (16 MB of GPU memory), start over.
constexpr size_t kMaxLoweredIndices = 4 * 1024 * 1024;
std::vector<uint32_t> g_scratch;

GLuint bound_element_buffer() {
  GLint name = 0;
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &name);
  return (GLuint)name;
}

void clear_lowered() {
  for (auto& [key, range] : g_lowered) {
    if (range.buffer) {
      glDeleteBuffers(1, &range.buffer);
    }
  }
  g_lowered.clear();
  g_lowered_indices = 0;
}

void draw_lowered_client(const uint32_t* indices, GLsizei count, GLenum mode) {
  g_scratch.clear();
  index_lowering::to_triangles((int)mode, indices, (size_t)count, &g_scratch);
  if (g_scratch.empty()) {
    return;
  }
  const GLuint bound = bound_element_buffer();
  if (bound) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  }
  glDrawElements(GL_TRIANGLES, (GLsizei)g_scratch.size(), GL_UNSIGNED_INT, g_scratch.data());
  if (bound) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bound);
  }
}

}  // namespace

void og_vita_buffer_data(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    auto& info = g_buffers[bound_element_buffer()];
    info.generation++;
    info.dynamic = usage != GL_STATIC_DRAW;
  }
  // vitaGL hands empty buffers to sce_gxm as they are
  if (size > 0) {
    glBufferData(target, size, data, usage);
  }
}

void og_vita_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    auto& info = g_buffers[bound_element_buffer()];
    info.generation++;
    info.dynamic = true;
  }
  glBufferSubData(target, offset, size, data);
}

void og_vita_draw_elements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  if (count <= 0) {
    return;
  }
  if (type != GL_UNSIGNED_INT || !index_lowering::can_lower((int)mode)) {
    glDrawElements(mode, count, type, indices);
    return;
  }

  const GLuint buffer = bound_element_buffer();
  if (!buffer) {
    // client memory
    const auto* src = static_cast<const uint32_t*>(indices);
    if (index_lowering::has_restart(src, count)) {
      draw_lowered_client(src, count, mode);
    } else {
      glDrawElements(mode, count, type, indices);
    }
    return;
  }

  const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(buffer);
  const uintptr_t offset = (uintptr_t)indices;
  if (!head->ptr || offset + (size_t)count * 4 > (size_t)head->size) {
    fprintf(stderr, "glDrawElements: indices %u..%u outside the %d-byte buffer\n", (unsigned)offset,
            (unsigned)(offset + count * 4), (int)head->size);
    return;
  }
  const auto* src =
      reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(head->ptr) + offset);
  const BufferInfo& info = g_buffers[buffer];

  if (info.dynamic) {
    if (index_lowering::has_restart(src, count)) {
      draw_lowered_client(src, count, mode);
    } else {
      glDrawElements(mode, count, type, indices);
    }
    return;
  }

  const RangeKey key{buffer, offset, count, mode};
  auto it = g_lowered.find(key);
  if (it == g_lowered.end() || it->second.generation != info.generation) {
    if (it != g_lowered.end()) {
      if (it->second.buffer) {
        glDeleteBuffers(1, &it->second.buffer);
      }
      g_lowered.erase(it);
    }
    LoweredRange range{info.generation, 0, 0};
    if (index_lowering::has_restart(src, count)) {
      g_scratch.clear();
      index_lowering::to_triangles((int)mode, src, (size_t)count, &g_scratch);
      range.count = (GLsizei)g_scratch.size();
      if (range.count) {
        if (g_lowered_indices + g_scratch.size() > kMaxLoweredIndices) {
          clear_lowered();
        }
        glGenBuffers(1, &range.buffer);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, range.buffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, g_scratch.size() * 4, g_scratch.data(),
                     GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
        g_lowered_indices += g_scratch.size();
      }
    } else {
      range.count = count;
    }
    it = g_lowered.emplace(key, range).first;
  }

  const LoweredRange& range = it->second;
  if (!range.buffer) {
    if (range.count == count) {
      glDrawElements(mode, count, type, indices);
    }
    return;
  }
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, range.buffer);
  glDrawElements(GL_TRIANGLES, range.count, GL_UNSIGNED_INT, nullptr);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
}

#endif
