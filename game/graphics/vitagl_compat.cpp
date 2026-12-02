/*!
 * @file vitagl_compat.cpp
 * The parts of vitagl_compat.h that keep state: indexed draws that sce_gxm can't take as they are.
 *
 * - Primitive restart: sce_gxm has none, and the renderers mark the ends of strips and fans with
 *   UINT32_MAX. Handed to sce_gxm, that index reads far outside the vertex buffer (Vita3K crashes
 *   copying the vertices it names).
 * - Indices past 65535: the background's vertex buffers hold up to ~420,000 vertices (a Geyser
 *   Rock tie tree). sce_gxm draws them with 32-bit indices, but 16-bit ones halve the index data
 *   and an emulator copies only the vertices a batch names. (Tie came out garbled in Vita3K
 *   builds before 4477, which overwrote vertex data copied from such buffers before the GPU read
 *   it; vita/tools/versions.sh pins a later one.)
 *
 * So a draw with either is drawn as a triangle list (index_lowering.h) in batches of 16-bit
 * indices, each batch with its vertex attributes moved to start at the batch's lowest vertex
 * (move_attribs).
 * - Indices in a GL_STATIC_DRAW buffer (which the loader may fill in pieces) are lowered once per
 *   draw range, into a buffer of their own that later draws of the same range reuse.
 * - Indices uploaded every frame (GL_STREAM_DRAW, GL_DYNAMIC_DRAW) are lowered at each draw and
 *   handed to vitaGL as client memory, which it copies.
 */

#ifdef __vita__

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <vitaGL.h>

#include "common/log/log.h"

#include "game/graphics/index_lowering.h"
#include <psp2/kernel/sysmem.h>

#include "fmt/format.h"

#ifdef OG_VITA_GL_TRACE
void og_vita_gl_trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#endif

// vitaGL's name for a buffer is a pointer to its vbo struct (source/shared.h), whose first member
// is the data. Reading the indices from there needs no copy of every index buffer.
struct og_vitagl_vbo_head {
  void* ptr;
  int32_t size;
  void* (*alloc_func)(size_t);
  // the frame a draw last used it in: vitaGL frees a deleted or re-uploaded buffer's data at once
  // unless this is within the last 4 frames (FRAME_PURGE_FREQ), else 4 frames later
  uint32_t last_frame;
};
constexpr uint32_t kVglObjNotUsed = 0xFFFFFFFF;  // vitaGL's OBJ_NOT_USED

// the bucket renderer running or being created (OpenGLRenderer.cpp)
extern std::string g_current_renderer;

// The draw check (vitagl_compat.h, which this file doesn't include: its macros would replace the
// vitaGL calls made here).
int og_vita_draw_check_state = -1;
void og_vita_check_draw(GLenum mode,
                        GLint first,
                        GLsizei count,
                        GLenum type,
                        const void* indices,
                        bool elements,
                        GLsizei instances = 1);

namespace {

using index_lowering::Batch;

// Buffers this layer makes itself with vitaGL's glGenBuffers (attribute views, lowered index
// lists), for the draw check: they're live without being in g_live_buffers.
std::unordered_set<GLuint> g_internal_buffers;

// Every draw this layer hands vitaGL goes through here, so OG_VITA_DRAW_CHECK sees it as sce_gxm
// will (after lowering and batching).
void vgl_draw_elements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  if (og_vita_draw_check_state != 0) {
    og_vita_check_draw(mode, 0, count, type, indices, true);
  }
  glDrawElements(mode, count, type, indices);
}

struct BufferInfo {
  uint32_t generation = 0;
  bool dynamic = false;
  // Element buffers uploaded each frame (stream, dynamic) stay here, in main memory, and are
  // drawn as client indices: vitaGL would allocate them anew at each upload and free them frames
  // later, and its pools and newlib's heap ran out of room in a block (a failed allocation crashed
  // Vita3K). Their draws are lowered on the CPU or copied by vitaGL anyway.
  std::vector<uint8_t> cpu;
  // or, borrowed (og_vita_buffer_data_borrowed), the caller's indices instead of the copy
  const uint8_t* borrowed = nullptr;
  size_t borrowed_size = 0;
  const uint8_t* data() const { return borrowed ? borrowed : cpu.data(); }
  size_t size() const { return borrowed ? borrowed_size : cpu.size(); }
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
  uint32_t generation = 0;
  bool as_is = false;  // no restart and no index past the batch span: draw the original
  GLuint buffer = 0;   // the 16-bit triangle list
  size_t indices = 0;  // in it
  std::vector<Batch> batches;
};

std::unordered_map<GLuint, BufferInfo> g_buffers;
std::unordered_map<RangeKey, LoweredRange, RangeKeyHash> g_lowered;
size_t g_lowered_indices = 0;
// Past this many lowered indices kept in buffers (8 MB of GPU memory), start over.
constexpr size_t kMaxLoweredIndices = 4 * 1024 * 1024;
std::vector<uint32_t> g_tris;
std::vector<uint16_t> g_u16;
std::vector<Batch> g_batches;

// Uploads are numbered across all buffers: vitaGL's names are pointers to its buffer objects, so a
// buffer made after another was deleted can have the same name. Its uploads must not look like the
// deleted buffer's, or its draws would reuse the deleted buffer's lowered indices (g_lowered).
uint32_t g_last_generation = 0;
uint32_t next_generation() {
  return ++g_last_generation;
}

GLuint bound_element_buffer() {
  GLint name = 0;
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &name);
  return (GLuint)name;
}

void clear_lowered() {
  for (auto& [key, range] : g_lowered) {
    if (range.buffer) {
      g_internal_buffers.erase(range.buffer);
      glDeleteBuffers(1, &range.buffer);
    }
  }
  g_lowered.clear();
  g_lowered_indices = 0;
}

// The most vertices a draw may span. Without memory mapping (MoltenVK on macOS), Vita3K copies each
// draw's vertices, from the stream's start to its highest index, into a ring of 64 MB per scene,
// and skips the scene's later draws once the ring is full ("The vertex ring is full of work not
// submitted yet"): actors, shrubs and shadows went missing where levels have big vertex buffers.
// So with OG_VITA_BATCH_SPAN=<n> (vita-data.py writes 1023 in Vita3K's emulator-env.txt), a draw
// whose highest index is past n is lowered into batches spanning at most n + 1 vertices, each
// starting at its lowest one. A Vita reads the vertices where they are, so it keeps the 16-bit
// limit alone, which needs fewer draws (rolling hills: 500 batches a frame against 3000): 65534,
// so no batch has the index 0xFFFF, the 16-bit primitive restart index of GPUs that have one. With
// 65535, village1's tie and tfrag batches had it (OG_VITA_DRAW_CHECK), the frames the Vita Slim's
// GPU crashed in; Vita3K's runs never made one (1023).
constexpr uint32_t kMaxBatchSpan = 0xFFFE;
uint32_t batch_span() {
  static const uint32_t span = [] {
    const char* env = std::getenv("OG_VITA_BATCH_SPAN");
    const int v = env ? std::atoi(env) : 0;
    return v > 0 && (uint32_t)v <= kMaxBatchSpan ? (uint32_t)v : kMaxBatchSpan;
  }();
  return span;
}

// OG_VITA_COPY_STATS=1: what Vita3K copies into its vertex ring a frame, by renderer, logged every
// 60 frames (og_vita_gl_copy_stats_frame). A draw copies, for each vertex stream, the vertices from
// its lowest index to its highest (Vita3K rebases the indices on the lowest one).
bool copy_stats() {
  static const bool on = [] {
    const char* env = std::getenv("OG_VITA_COPY_STATS");
    return env && env[0] == '1';
  }();
  return on;
}
struct CopyStats {
  uint64_t bytes = 0;  // copied
  uint64_t used = 0;   // of them, in vertices the draws name
  uint64_t draws = 0;
};
std::unordered_map<std::string, CopyStats> g_copy_frame;
// and glBufferData calls of 128 KB or more since the last log, by renderer: vitaGL allocates new
// storage at each, and frees the old a few frames later
std::unordered_map<std::string, std::pair<uint32_t, uint64_t>> g_uploads;

// the bytes a vertex copies: vitaGL gives each enabled attribute a stream of its own (interleaved
// ones all point at the same data), and Vita3K copies each stream with its stride
uint32_t vertex_copy_bytes() {
  uint32_t total = 0;
  for (GLuint i = 0; i < 16; i++) {
    GLint enabled = 0;
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
    if (!enabled) {
      continue;
    }
    GLint buffer = 0, stride = 0, size = 0, type = 0;
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
    if (!stride) {
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
      stride = size * (type == GL_FLOAT || type == GL_UNSIGNED_INT || type == GL_INT ? 4
                       : type == GL_SHORT || type == GL_UNSIGNED_SHORT               ? 2
                                                                                     : 1);
    }
    (void)buffer;
    total += (uint32_t)stride;
  }
  return total;
}

void count_copy(uint32_t vertices, uint32_t used) {
  auto& s = g_copy_frame[g_current_renderer];
  const uint32_t bytes = vertex_copy_bytes();
  s.bytes += (uint64_t)vertices * bytes;
  s.used += (uint64_t)used * bytes;
  s.draws++;
}

// the distinct vertices among `count` indices, all in lo..lo + span
std::vector<uint8_t> g_seen;
template <typename T>
uint32_t distinct(const T* indices, size_t count, uint32_t lo, uint32_t span) {
  g_seen.assign(span + 1, 0);
  uint32_t n = 0;
  for (size_t i = 0; i < count; i++) {
    uint8_t& s = g_seen[indices[i] - lo];
    n += !s;
    s = 1;
  }
  return n;
}

// the vertices a draw of `count` indices (of `type`) at `indices` copies
void count_copy_indices(GLenum type, const void* indices, GLsizei count) {
  uint32_t lo = UINT32_MAX, hi = 0;
  for (GLsizei i = 0; i < count; i++) {
    const uint32_t v = type == GL_UNSIGNED_INT     ? static_cast<const uint32_t*>(indices)[i]
                       : type == GL_UNSIGNED_SHORT ? static_cast<const uint16_t*>(indices)[i]
                                                   : static_cast<const uint8_t*>(indices)[i];
    lo = v < lo ? v : lo;
    hi = v > hi ? v : hi;
  }
  if (lo <= hi) {
    const uint32_t used = type == GL_UNSIGNED_INT
                              ? distinct(static_cast<const uint32_t*>(indices), count, lo, hi - lo)
                          : type == GL_UNSIGNED_SHORT
                              ? distinct(static_cast<const uint16_t*>(indices), count, lo, hi - lo)
                              : distinct(static_cast<const uint8_t*>(indices), count, lo, hi - lo);
    count_copy(hi - lo + 1, used);
  }
}

// Whether the indices need lowering: a restart, or an index past the batch span.
bool needs_lowering(const uint32_t* indices, GLsizei count) {
  const uint32_t span = batch_span();
  for (GLsizei i = 0; i < count; i++) {
    if (indices[i] > span) {
      return true;  // includes the restart index
    }
  }
  return false;
}

// Lowers to g_u16 and g_batches.
void lower(GLenum mode, const uint32_t* indices, GLsizei count) {
  g_tris.clear();
  g_u16.clear();
  g_batches.clear();
  index_lowering::to_triangles((int)mode, indices, (size_t)count, &g_tris);
  index_lowering::to_u16_batches(g_tris.data(), g_tris.size(), &g_u16, &g_batches, batch_span());
}

// The enabled vertex attributes of the bound vertex array, to point them at a batch's base vertex.
// That can't be done with the attributes' offsets: vitaGL passes a buffer's attribute offsets to
// sce_gxm, which holds them in 16 bits. Instead each attribute's buffer is replaced by a view: a
// vitaGL buffer of our own whose data pointer is into the original buffer, at the base vertex.
// Views are never given data or deleted, so vitaGL never frees what they point into.
struct Attrib {
  GLuint index;
  GLint buffer, size, type, normalized, stride;
  uintptr_t offset;
  GLuint view;
};
std::vector<Attrib> g_attribs;
std::vector<GLuint> g_views;  // reused across draws: sce_gxm takes the pointer at each draw

void read_attribs() {
  g_attribs.clear();
  for (GLuint i = 0; i < 16; i++) {
    GLint enabled = 0;
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
    if (!enabled) {
      continue;
    }
    Attrib a{i, 0, 0, 0, 0, 0, 0, 0};
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a.buffer);
    if (!a.buffer) {
      continue;  // client memory: not used by the renderer
    }
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a.size);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a.type);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a.normalized);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a.stride);
    void* pointer = nullptr;
    glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    a.offset = (uintptr_t)pointer;
    g_attribs.push_back(a);
  }
  // one view per buffer and stride
  size_t views = 0;
  for (size_t i = 0; i < g_attribs.size(); i++) {
    for (size_t j = 0; j < i && !g_attribs[i].view; j++) {
      if (g_attribs[j].buffer == g_attribs[i].buffer &&
          g_attribs[j].stride == g_attribs[i].stride) {
        g_attribs[i].view = g_attribs[j].view;
      }
    }
    if (!g_attribs[i].view) {
      if (views == g_views.size()) {
        GLuint view;
        glGenBuffers(1, &view);
        g_internal_buffers.insert(view);
        g_views.push_back(view);
      }
      g_attribs[i].view = g_views[views++];
    }
  }
}

void move_attribs(uint32_t base) {
  for (auto& a : g_attribs) {
    const auto* original = reinterpret_cast<const og_vitagl_vbo_head*>(a.buffer);
    auto* view = reinterpret_cast<og_vitagl_vbo_head*>(a.view);
    const uint32_t skip = base * (uint32_t)a.stride;
    view->ptr = static_cast<uint8_t*>(original->ptr) + skip;
    view->size = original->size - (int32_t)skip;
    glBindBuffer(GL_ARRAY_BUFFER, a.view);
    glVertexAttribPointer(a.index, a.size, a.type, (GLboolean)a.normalized, a.stride,
                          (const void*)a.offset);
  }
}

void restore_attribs() {
  for (auto& a : g_attribs) {
    glBindBuffer(GL_ARRAY_BUFFER, a.buffer);
    glVertexAttribPointer(a.index, a.size, a.type, (GLboolean)a.normalized, a.stride,
                          (const void*)a.offset);
  }
}

// Draws batches of 16-bit triangles: from the bound element buffer when `indices` is null (the
// batches' first index is an offset in it), else from client memory.
void draw_batches(const std::vector<Batch>& batches, const uint16_t* indices) {
  bool moved = false;
  GLint array_buffer = 0;
  for (auto& b : batches) {
    if (b.base != 0 || moved) {
      if (!moved) {
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
        read_attribs();
        moved = true;
      }
      move_attribs(b.base);
    }
    const void* src = indices ? (const void*)(indices + b.first) : (const void*)(b.first * 2);
    if (copy_stats()) {
      // a batch drawn from a buffer (indices null) was lowered from g_u16 when it was made: its
      // indices are only in the GPU's copy, so count the span as used
      count_copy(b.span + 1,
                 indices ? distinct(indices + b.first, b.count, 0, b.span) : b.span + 1);
    }
    vgl_draw_elements(GL_TRIANGLES, (GLsizei)b.count, GL_UNSIGNED_SHORT, src);
  }
  if (moved) {
    // vitaGL marks the views as used, not the buffers they point into: mark those too, or deleting
    // or re-uploading one (a level unloading, a stream buffer's next upload) frees data the GPU
    // still reads in frames not drawn yet
    for (auto& a : g_attribs) {
      auto* original = reinterpret_cast<og_vitagl_vbo_head*>(a.buffer);
      const uint32_t used = reinterpret_cast<const og_vitagl_vbo_head*>(a.view)->last_frame;
      if (used != kVglObjNotUsed &&
          (original->last_frame == kVglObjNotUsed || (int32_t)(used - original->last_frame) > 0)) {
        original->last_frame = used;
      }
    }
    restore_attribs();
    glBindBuffer(GL_ARRAY_BUFFER, array_buffer);
  }
}

// Lowers and draws indices from client memory, with no element buffer bound during the draws.
void draw_lowered_client(GLenum mode, const uint32_t* indices, GLsizei count) {
  lower(mode, indices, count);
  if (g_batches.empty()) {
    return;
  }
  const GLuint bound = bound_element_buffer();
  if (bound) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  }
  draw_batches(g_batches, g_u16.data());
  if (bound) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, bound);
  }
}

#ifdef OG_VITA_GL_TRACE
// The highest index against the vertices attribute 0's buffer holds: an index past them reads
// memory outside the buffer.
void trace_vertex_range(const uint32_t* indices, GLsizei count) {
  uint32_t top = 0;
  for (GLsizei i = 0; i < count; i++) {
    if (indices[i] != index_lowering::kRestart && indices[i] > top) {
      top = indices[i];
    }
  }
  GLint vbo = 0, stride = 0;
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &vbo);
  glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
  const int size = vbo ? reinterpret_cast<const og_vitagl_vbo_head*>(vbo)->size : -1;
  const int vertices = stride > 0 && size > 0 ? size / stride : -1;
  og_vita_gl_trace("indices: top %u, %d vertices (stride %d)%s", top, vertices, (int)stride,
                   vertices >= 0 && top >= (uint32_t)vertices ? " OUT OF RANGE" : "");
}
#endif

// What the renderer has handed vitaGL, for the memory log (vitaGL's own statistics are wrong in
// Vita3K): buffer sizes by name, and textures' first levels.
struct Allocation {
  size_t bytes = 0;
  bool stream = false;
  int where = 0;  // kWhere*
  std::string renderer;  // the bucket renderer that made it
};
std::unordered_map<GLuint, Allocation> g_buffer_bytes;
std::unordered_map<GLuint, size_t> g_texture_bytes;
std::unordered_map<GLuint, int> g_texture_where;  // kWhere* of each counted texture
size_t g_static_total = 0, g_stream_total = 0, g_texture_total = 0;
// where vitaGL put a buffer: video memory, newlib's heap (its fallback), or its main memory pools
enum { kWhereVideo, kWhereHeap, kWherePool, kWhereCount };
size_t g_where_total[kWhereCount] = {};
size_t g_texture_where_total[kWhereCount] = {};

int where_is(const void* ptr) {
  static SceUID heap = -1;
  if (heap < 0) {
    void* probe = malloc(16);
    heap = sceKernelFindMemBlockByAddr(probe, 1);
    free(probe);
  }
  SceUID block = sceKernelFindMemBlockByAddr(ptr, 1);
  if (block >= 0 && block == heap) {
    return kWhereHeap;
  }
  SceKernelMemBlockInfo info{};
  info.size = sizeof(info);
  if (sceKernelGetMemBlockInfoByAddr(const_cast<void*>(ptr), &info) >= 0 &&
      info.type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW) {
    return kWhereVideo;
  }
  return kWherePool;
}

GLuint bound(GLenum binding) {
  GLint name = 0;
  glGetIntegerv(binding, &name);
  return (GLuint)name;
}
}  // namespace

void og_vita_gl_memory(size_t* static_buffers, size_t* stream_buffers, size_t* textures) {
  *static_buffers = g_static_total;
  *stream_buffers = g_stream_total;
  *textures = g_texture_total;
}

void og_vita_gl_texture_places(size_t* video, size_t* heap, size_t* pools) {
  *video = g_texture_where_total[kWhereVideo];
  *heap = g_texture_where_total[kWhereHeap];
  *pools = g_texture_where_total[kWherePool];
}

std::string og_vita_stream_buffers_by_renderer() {
  std::unordered_map<std::string, size_t> by;
  for (auto& [name, a] : g_buffer_bytes) {
    if (a.stream) {
      by[a.renderer.empty() ? "-" : a.renderer] += a.bytes;
    }
  }
  std::vector<std::pair<size_t, std::string>> sorted;
  for (auto& [r, b] : by) {
    sorted.emplace_back(b, r);
  }
  std::sort(sorted.rbegin(), sorted.rend());
  std::string out;
  for (size_t i = 0; i < sorted.size() && i < 10; i++) {
    out += fmt::format("{}{} {:.1f} MB", i ? ", " : "", sorted[i].second,
                       sorted[i].first / 1048576.0);
  }
  return out;
}

void og_vita_gl_buffer_places(size_t* video, size_t* heap, size_t* pools) {
  *video = g_where_total[kWhereVideo];
  *heap = g_where_total[kWhereHeap];
  *pools = g_where_total[kWherePool];
}

// vitaGL's names are pointers to its objects, so deleting a name twice or one never made frees
// memory that isn't the object's: newlib's heap was corrupted when the loader unloaded a level
// (it deletes a level's hfrag index buffer twice, and buffers Jak 1 never makes). Only live names
// are deleted.
std::unordered_set<GLuint> g_live_buffers, g_live_textures;

void og_vita_gen_buffers(GLsizei n, GLuint* buffers) {
  glGenBuffers(n, buffers);
  for (GLsizei i = 0; i < n; i++) {
    g_live_buffers.insert(buffers[i]);
  }
}

void og_vita_gen_textures(GLsizei n, GLuint* textures) {
  glGenTextures(n, textures);
  for (GLsizei i = 0; i < n; i++) {
    g_live_textures.insert(textures[i]);
  }
}

void og_vita_delete_buffers(GLsizei n, const GLuint* buffers) {
  for (GLsizei i = 0; i < n; i++) {
    if (!g_live_buffers.erase(buffers[i])) {
      continue;
    }
    glDeleteBuffers(1, &buffers[i]);
    auto it = g_buffer_bytes.find(buffers[i]);
    if (it != g_buffer_bytes.end()) {
      (it->second.stream ? g_stream_total : g_static_total) -= it->second.bytes;
      g_where_total[it->second.where] -= it->second.bytes;
      g_buffer_bytes.erase(it);
    }
    g_buffers.erase(buffers[i]);
    // and the indices lowered from it, which a later buffer with the same name must not find
    for (auto it = g_lowered.begin(); it != g_lowered.end();) {
      if (it->first.buffer == buffers[i]) {
        if (it->second.buffer) {
          g_internal_buffers.erase(it->second.buffer);
          glDeleteBuffers(1, &it->second.buffer);
        }
        g_lowered_indices -= it->second.indices;
        it = g_lowered.erase(it);
      } else {
        ++it;
      }
    }
  }
}

void og_vita_delete_textures(GLsizei n, const GLuint* textures) {
  for (GLsizei i = 0; i < n; i++) {
    if (!g_live_textures.erase(textures[i])) {
      continue;
    }
    glDeleteTextures(1, &textures[i]);
    auto it = g_texture_bytes.find(textures[i]);
    if (it != g_texture_bytes.end()) {
      g_texture_total -= it->second;
      auto w = g_texture_where.find(textures[i]);
      if (w != g_texture_where.end()) {
        g_texture_where_total[w->second] -= it->second;
        g_texture_where.erase(w);
      }
      g_texture_bytes.erase(it);
    }
  }
}

namespace {
// Reports, once per renderer, a big texture or static buffer whose storage is made again: vitaGL
// allocates new memory for each, and frees the old only frames later (a texture's glTexImage2D, a
// static buffer's glBufferSubData while it was drawn in the last frames).
void report_remade(const char* what, size_t bytes) {
  static std::set<std::string> reported;
  if (bytes >= 256 * 1024 && reported.insert(std::string(what) + g_current_renderer).second) {
    lg::info("[vita] {} of {} KB made again in {}", what, (int)(bytes / 1024), g_current_renderer);
  }
}
}  // namespace

void og_vita_place_texture() {
  const GLuint name = bound(GL_TEXTURE_BINDING_2D);
  auto bytes = g_texture_bytes.find(name);
  const void* data = vglGetTexDataPointer(GL_TEXTURE_2D);
  if (bytes == g_texture_bytes.end() || !data) {
    return;
  }
  auto w = g_texture_where.find(name);
  if (w != g_texture_where.end()) {
    g_texture_where_total[w->second] -= bytes->second;
  }
  const int where = where_is(data);
  g_texture_where[name] = where;
  g_texture_where_total[where] += bytes->second;
}

void og_vita_count_texture(size_t bytes) {
  const GLuint name = bound(GL_TEXTURE_BINDING_2D);
  auto& entry = g_texture_bytes[name];
  if (entry) {
    report_remade("texture", bytes);
  } else if (bytes >= 512 * 1024) {
    // the big ones (render targets, mostly), for the memory budget
    lg::info("[vita] {} KB texture made in {}", (int)(bytes / 1024), g_current_renderer);
  }
  g_texture_total += bytes - entry;
  entry = bytes;
}

namespace {
// What vitaGL allocated this frame for the renderers' buffer uploads, by renderer: each
// glBufferData of a buffer drawn in the last frames gets new memory (the old is freed 4 frames
// later), and so does each glBufferSubData, for the whole buffer
std::unordered_map<std::string, uint64_t> g_frame_uploads;
uint64_t g_upload_peak = 0;     // the most in one frame since og_vita_take_upload_peak
std::string g_upload_peak_top;  // that frame's biggest, by renderer
}  // namespace

void og_vita_upload_frame_end() {
  uint64_t total = 0, top = 0;
  const std::string* top_name = nullptr;
  for (auto& [name, bytes] : g_frame_uploads) {
    total += bytes;
    if (bytes > top) {
      top = bytes;
      top_name = &name;
    }
  }
  if (total > g_upload_peak) {
    g_upload_peak = total;
    g_upload_peak_top = top_name ? fmt::format("{} {:.1f} MB", *top_name, top / 1048576.0) : "";
  }
  g_frame_uploads.clear();
}

uint64_t og_vita_take_upload_peak(std::string* top) {
  const uint64_t peak = g_upload_peak;
  *top = g_upload_peak_top;
  g_upload_peak = 0;
  g_upload_peak_top.clear();
  return peak;
}

void og_vita_buffer_data(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    const GLuint name = bound_element_buffer();
    auto& info = g_buffers[name];
    info.generation = next_generation();
    info.dynamic = usage != GL_STATIC_DRAW;
    info.borrowed = nullptr;
    info.borrowed_size = 0;
    if (info.dynamic && name) {
      info.cpu.resize(size > 0 ? (size_t)size : 0);
      if (data && size > 0) {
        memcpy(info.cpu.data(), data, (size_t)size);
      }
      return;
    }
    std::vector<uint8_t>().swap(info.cpu);
  }
  // vitaGL hands empty buffers to sce_gxm as they are
  if (size > 0) {
    glBufferData(target, size, data, usage);
    if (usage != GL_STATIC_DRAW) {
      g_frame_uploads[g_current_renderer] += (uint64_t)size;
    }
  }
  // the memory log's accounting
  const GLenum binding = target == GL_ELEMENT_ARRAY_BUFFER ? GL_ELEMENT_ARRAY_BUFFER_BINDING
                         : target == GL_ARRAY_BUFFER       ? GL_ARRAY_BUFFER_BINDING
                                                           : 0;
  if (binding) {
    const GLuint name = bound(binding);
    auto& a = g_buffer_bytes[name];
    (a.stream ? g_stream_total : g_static_total) -= a.bytes;
    g_where_total[a.where] -= a.bytes;
    a.bytes = size > 0 ? (size_t)size : 0;
    a.stream = usage != GL_STATIC_DRAW;
    a.renderer = g_current_renderer;
    a.where = size > 0 ? where_is(reinterpret_cast<const og_vitagl_vbo_head*>(name)->ptr) : 0;
    if (size >= 128 * 1024 && copy_stats()) {
      auto& u = g_uploads[g_current_renderer];
      u.first++;
      u.second += (uint64_t)size;
    }
    if (size >= 1024 * 1024 && a.stream) {
      // the renderers' big per-frame buffers, by renderer (OpenGLRenderer.cpp), when one is bigger
      // than that renderer's before (Jak 2's particles size theirs to each frame's sprites)
      static std::unordered_map<std::string, GLsizeiptr> biggest;
      auto& b = biggest[g_current_renderer];
      if (size > b) {
        b = size;
        lg::info("[vita] {} KB stream buffer in {}", (int)(size / 1024), g_current_renderer);
      }
    }
    (a.stream ? g_stream_total : g_static_total) += a.bytes;
    g_where_total[a.where] += a.bytes;
  }
}

void og_vita_buffer_data_borrowed(GLsizeiptr size, const void* data) {
  const GLuint name = bound_element_buffer();
  if (!name) {
    return;
  }
  auto& info = g_buffers[name];
  info.generation = next_generation();
  info.dynamic = true;
  std::vector<uint8_t>().swap(info.cpu);
  info.borrowed = static_cast<const uint8_t*>(data);
  info.borrowed_size = size > 0 ? (size_t)size : 0;
}

void og_vita_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
  if (target == GL_ELEMENT_ARRAY_BUFFER) {
    // the loader fills static buffers in pieces: that's still one upload
    auto& info = g_buffers[bound_element_buffer()];
    info.generation = next_generation();
    if (info.borrowed) {
      // the caller's indices aren't this layer's to change: a copy of them from here on
      info.cpu.assign(info.borrowed, info.borrowed + info.borrowed_size);
      info.borrowed = nullptr;
      info.borrowed_size = 0;
    }
    if (info.dynamic) {
      if ((size_t)(offset + size) <= info.cpu.size()) {
        memcpy(info.cpu.data() + offset, data, (size_t)size);
      }
      return;
    }
  }
  if (target == GL_ARRAY_BUFFER) {
    auto it = g_buffer_bytes.find(bound(GL_ARRAY_BUFFER_BINDING));
    if (it != g_buffer_bytes.end() && !it->second.stream) {
      report_remade("static vertex buffer", it->second.bytes);
    }
    if (it != g_buffer_bytes.end() && it->second.stream) {
      g_frame_uploads[g_current_renderer] += it->second.bytes;
    }
  }
  glBufferSubData(target, offset, size, data);
}

void og_vita_draw_elements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  if (count <= 0) {
    return;
  }
  const GLuint buffer = bound_element_buffer();
  if (type != GL_UNSIGNED_INT || !index_lowering::can_lower((int)mode)) {
    auto it = buffer ? g_buffers.find(buffer) : g_buffers.end();
    if (it == g_buffers.end() || !it->second.dynamic) {
      if (copy_stats()) {
        const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(buffer);
        count_copy_indices(
            type, buffer ? static_cast<const uint8_t*>(head->ptr) + (uintptr_t)indices : indices,
            count);
      }
      vgl_draw_elements(mode, count, type, indices);
      return;
    }
  }

  if (!buffer) {
    // client memory
    const auto* src = static_cast<const uint32_t*>(indices);
    if (needs_lowering(src, count)) {
      draw_lowered_client(mode, src, count);
    } else {
      if (copy_stats()) {
        count_copy_indices(type, indices, count);
      }
      vgl_draw_elements(mode, count, type, indices);
    }
    return;
  }

  const uintptr_t offset = (uintptr_t)indices;
  {
    auto it = g_buffers.find(buffer);
    if (it != g_buffers.end() && it->second.dynamic) {
      // kept in main memory (BufferInfo::cpu): drawn as client indices
      const size_t bytes = type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : 1;
      if (offset + (size_t)count * bytes > it->second.size()) {
        static int n = 0;
        if (n++ < 20) {
          lg::error("[vita] glDrawElements: indices {}..{} outside the {}-byte client copy in {}",
                    (unsigned)offset, (unsigned)(offset + count * bytes), it->second.size(),
                    g_current_renderer);
        }
        return;
      }
      const uint8_t* src = it->second.data() + offset;
      if (type == GL_UNSIGNED_INT && index_lowering::can_lower((int)mode) &&
          needs_lowering(reinterpret_cast<const uint32_t*>(src), count)) {
        draw_lowered_client(mode, reinterpret_cast<const uint32_t*>(src), count);
      } else {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
        if (copy_stats()) {
          count_copy_indices(type, src, count);
        }
        vgl_draw_elements(mode, count, type, src);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
      }
      return;
    }
  }

  const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(buffer);
  if (!head->ptr || offset + (size_t)count * 4 > (size_t)head->size) {
    static int n = 0;
    if (n++ < 20) {
      lg::error("[vita] glDrawElements: indices {}..{} outside the {}-byte buffer (ptr {}) in {}",
                (unsigned)offset, (unsigned)(offset + count * 4), (int)head->size, head->ptr,
                g_current_renderer);
    }
    return;
  }
  const auto* src =
      reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(head->ptr) + offset);
  const BufferInfo& info = g_buffers[buffer];
#ifdef OG_VITA_GL_TRACE
  trace_vertex_range(src, count);
#endif

  if (info.dynamic) {
    if (needs_lowering(src, count)) {
      draw_lowered_client(mode, src, count);
    } else {
      if (copy_stats()) {
        count_copy_indices(type, src, count);
      }
      vgl_draw_elements(mode, count, type, indices);
    }
    return;
  }

  const RangeKey key{buffer, offset, count, mode};
  auto it = g_lowered.find(key);
  if (it == g_lowered.end() || it->second.generation != info.generation) {
    if (it != g_lowered.end()) {
      if (it->second.buffer) {
        g_internal_buffers.erase(it->second.buffer);
        glDeleteBuffers(1, &it->second.buffer);
      }
      g_lowered_indices -= it->second.indices;
      g_lowered.erase(it);
    }
    LoweredRange range;
    range.generation = info.generation;
    if (needs_lowering(src, count)) {
      lower(mode, src, count);
      range.batches = g_batches;
      if (!g_u16.empty()) {
        if (g_lowered_indices + g_u16.size() > kMaxLoweredIndices) {
          static int logged = 0;
          if (logged++ < 5) {
            lg::info("[vita] lowered indices past {} in {}: starting over", kMaxLoweredIndices,
                     g_current_renderer);
          }
          clear_lowered();
        }
        glGenBuffers(1, &range.buffer);
        g_internal_buffers.insert(range.buffer);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, range.buffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, g_u16.size() * 2, g_u16.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
        g_lowered_indices += g_u16.size();
        range.indices = g_u16.size();
      }
    } else {
      range.as_is = true;
    }
    it = g_lowered.emplace(key, std::move(range)).first;
  }

  const LoweredRange& range = it->second;
  if (range.as_is) {
    if (copy_stats()) {
      count_copy_indices(type, src, count);
    }
    vgl_draw_elements(mode, count, type, indices);
    return;
  }
  if (!range.buffer) {
    return;
  }
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, range.buffer);
  draw_batches(range.batches, nullptr);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
}

// ---- OG_VITA_DRAW_CHECK (vitagl_compat.h) ----
namespace {
struct UboBinding {
  GLuint buffer = 0;
  GLintptr offset = 0;
  GLsizeiptr size = -1;  // -1: the whole buffer (glBindBufferBase)
};
UboBinding g_ubo_bindings[16];

uint64_t g_check_frame = 0;
uint32_t g_check_draws = 0, g_check_bad_draws = 0, g_check_client_streams = 0;
uint32_t g_check_max_count = 0;
std::string g_check_max_count_renderer;
std::unordered_set<std::string> g_check_reported;  // kind + renderer
std::unordered_map<std::string, uint32_t> g_check_kinds_frame;  // kind -> draws, this frame
uint64_t g_check_total_bad = 0;
uint32_t g_check_frames_logged = 0;

bool buffer_live(GLuint name) {
  return g_live_buffers.count(name) || g_internal_buffers.count(name);
}

uint32_t attrib_type_bytes(GLint type) {
  switch (type) {
    case GL_FLOAT:
    case GL_INT:
    case GL_UNSIGNED_INT:
    case GL_FIXED:
      return 4;
    case GL_HALF_FLOAT:
    case GL_HALF_FLOAT_OES:
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
      return 2;
    default:
      return 1;
  }
}

// one violation in the current draw: logged the first time its kind comes from this renderer
void violation(bool* bad, const char* kind, const std::string& detail) {
  *bad = true;
  g_check_kinds_frame[kind]++;
  if (g_check_reported.insert(std::string(kind) + "|" + g_current_renderer).second) {
    lg::error("[vita] draw check: {} in {} (frame {}): {}", kind, g_current_renderer,
              g_check_frame, detail);
  }
}
}  // namespace

void og_vita_note_buffer_range(GLenum target,
                               GLuint index,
                               GLuint buffer,
                               GLintptr offset,
                               GLsizeiptr size) {
  if (target == GL_UNIFORM_BUFFER && index < 16) {
    g_ubo_bindings[index] = {buffer, offset, size};
  }
}

void og_vita_check_draw(GLenum mode,
                        GLint first,
                        GLsizei count,
                        GLenum type,
                        const void* indices,
                        bool elements,
                        GLsizei instances) {
  if (og_vita_draw_check_state < 0) {
    const char* env = std::getenv("OG_VITA_DRAW_CHECK");
    og_vita_draw_check_state = env && env[0] == '1' ? 1 : 0;
    if (og_vita_draw_check_state) {
      lg::info("[vita] draw check on (OG_VITA_DRAW_CHECK=1)");
    }
  }
  if (!og_vita_draw_check_state || count <= 0) {
    return;
  }
  g_check_draws++;
  if ((uint32_t)count > g_check_max_count) {
    g_check_max_count = (uint32_t)count;
    g_check_max_count_renderer = g_current_renderer;
  }
  bool bad = false;

  // the vertices the draw reads: lo..hi
  uint32_t lo = 0, hi = 0;
  if (elements) {
    const uint32_t isz = type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : 1;
    const GLuint ebo = bound(GL_ELEMENT_ARRAY_BUFFER_BINDING);
    const uint8_t* src = nullptr;
    if (ebo) {
      if (!buffer_live(ebo)) {
        violation(&bad, "deleted element buffer", fmt::format("name {:#x}, {} indices", ebo, count));
        g_check_bad_draws++;
        return;  // its struct may be freed: don't read it
      }
      const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(ebo);
      const size_t need = (uintptr_t)indices + (size_t)count * isz;
      if (!head->ptr || head->size <= 0) {
        violation(&bad, "empty element buffer",
                  fmt::format("ptr {}, size {}, {} indices", head->ptr, (int)head->size, count));
        g_check_bad_draws++;
        return;
      }
      if (need > (size_t)head->size) {
        violation(&bad, "indices past their element buffer",
                  fmt::format("offset {} + {} indices x {} = {} > {} bytes", (uintptr_t)indices,
                              count, isz, need, (int)head->size));
        g_check_bad_draws++;
        return;
      }
      src = static_cast<const uint8_t*>(head->ptr) + (uintptr_t)indices;
    } else {
      if (!indices) {
        violation(&bad, "null client indices", fmt::format("{} indices", count));
        g_check_bad_draws++;
        return;
      }
      src = static_cast<const uint8_t*>(indices);
    }
    lo = UINT32_MAX;
    bool restart = false;
    for (GLsizei i = 0; i < count; i++) {
      const uint32_t v = isz == 4   ? reinterpret_cast<const uint32_t*>(src)[i]
                         : isz == 2 ? reinterpret_cast<const uint16_t*>(src)[i]
                                    : src[i];
      restart |= isz == 4 ? v == UINT32_MAX : isz == 2 ? v == 0xFFFF : false;
      lo = v < lo ? v : lo;
      hi = v > hi ? v : hi;
    }
    if (restart) {
      violation(&bad, "primitive restart index reached vitaGL",
                fmt::format("{} indices of {} bytes, mode {}", count, isz, (int)mode));
    }
  } else {
    lo = (uint32_t)first;
    hi = (uint32_t)first + (uint32_t)count - 1;
  }

  // each enabled attribute's buffer must hold vertex hi
  for (GLuint i = 0; i < 16; i++) {
    GLint enabled = 0;
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &enabled);
    if (!enabled) {
      continue;
    }
    GLint buffer = 0, size = 0, atype = 0, stride = 0;
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &atype);
    glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
    void* pointer = nullptr;
    glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    const uint32_t abytes = (uint32_t)size * attrib_type_bytes(atype);
    const uint32_t step = stride ? (uint32_t)stride : abytes;
    if (!buffer) {
      // client memory: vitaGL copies vertices 0..hi from it
      g_check_client_streams++;
      if (!pointer) {
        violation(&bad, "null client vertex pointer", fmt::format("attribute {}", i));
      }
      continue;
    }
    if (!buffer_live((GLuint)buffer)) {
      violation(&bad, "deleted vertex buffer",
                fmt::format("attribute {}, name {:#x}, vertices {}..{}", i, (unsigned)buffer, lo,
                            hi));
      continue;  // its struct may be freed
    }
    const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(buffer);
    if (!head->ptr || head->size <= 0) {
      violation(&bad, "empty vertex buffer",
                fmt::format("attribute {}, ptr {}, size {}", i, head->ptr, (int)head->size));
      continue;
    }
    const uint64_t need = (uint64_t)(uintptr_t)pointer + (uint64_t)hi * step + abytes;
    if (need > (uint64_t)head->size) {
      violation(&bad, "vertices past their buffer",
                fmt::format("attribute {}: offset {} + vertex {} x stride {} + {} = {} > {} bytes "
                            "({} vertices; draw of {}, vertices {}..{}, {} instances)",
                            i, (uintptr_t)pointer, hi, step, abytes, need, (int)head->size,
                            ((int)head->size - (int)(uintptr_t)pointer) / (int)(step ? step : 1),
                            count, lo, hi, instances));
    }
    if (atype == GL_INT || atype == GL_UNSIGNED_INT || atype == GL_FIXED) {
      violation(&bad, "attribute type vitaGL rejects", fmt::format("attribute {}, type {:#x}", i,
                                                                   (unsigned)atype));
    }
  }

  // uniform buffers bound for the program
  GLint program = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  if (program) {
    for (GLuint i = 0; i < 16; i++) {
      const auto& b = g_ubo_bindings[i];
      if (!b.buffer) {
        continue;
      }
      if (!buffer_live(b.buffer)) {
        violation(&bad, "deleted uniform buffer (may be unused)",
                  fmt::format("binding {}, name {:#x}", i, b.buffer));
        continue;
      }
      const auto* head = reinterpret_cast<const og_vitagl_vbo_head*>(b.buffer);
      if (!head->ptr || head->size <= 0) {
        violation(&bad, "empty uniform buffer (may be unused)",
                  fmt::format("binding {}, ptr {}, size {}", i, head->ptr, (int)head->size));
      } else if (b.size >= 0 && (uint64_t)b.offset + (uint64_t)b.size > (uint64_t)head->size) {
        violation(&bad, "uniform range past its buffer",
                  fmt::format("binding {}: offset {} + size {} > {} bytes", i, (long)b.offset,
                              (long)b.size, (int)head->size));
      }
    }
  }

  // textures bound to the units (a unit the program doesn't sample is harmless)
  GLint active = 0;
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
  for (GLuint u = 0; u < 16; u++) {
    glActiveTexture(GL_TEXTURE0 + u);
    GLint tex = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    if (tex && !g_live_textures.count((GLuint)tex)) {
      violation(&bad, "deleted texture bound (may be unused)",
                fmt::format("unit {}, texture {}", u, tex));
    } else if (tex && !glIsTexture((GLuint)tex)) {
      violation(&bad, "texture vitaGL doesn't know bound (may be unused)",
                fmt::format("unit {}, texture {}", u, tex));
    }
  }
  glActiveTexture((GLenum)active);

  g_check_bad_draws += bad;
}

void og_vita_draw_check_frame(uint64_t frame) {
  g_check_frame = frame + 1;
  if (og_vita_draw_check_state != 1) {
    return;
  }
  if (g_check_bad_draws && (g_check_frames_logged < 20 || frame % 300 == 0)) {
    g_check_frames_logged++;
    std::string kinds;
    for (auto& [kind, n] : g_check_kinds_frame) {
      kinds += fmt::format(" {} x{};", kind, n);
    }
    lg::error("[vita] draw check, frame {}: {} of {} draws with violations:{}", frame,
              g_check_bad_draws, g_check_draws, kinds);
  }
  if (frame % 300 == 0) {
    lg::info(
        "[vita] draw check, frame {}: {} draws in it, {} draws with violations since the start; "
        "{} client vertex streams in it (copied by vitaGL); largest draw since the last line {} "
        "vertices ({})",
        frame, g_check_draws, g_check_total_bad + g_check_bad_draws, g_check_client_streams,
        g_check_max_count, g_check_max_count_renderer);
    g_check_max_count = 0;
  }
  g_check_total_bad += g_check_bad_draws;
  g_check_draws = 0;
  g_check_bad_draws = 0;
  g_check_client_streams = 0;
  g_check_kinds_frame.clear();
}

// vita_display.cpp, after each frame: OG_VITA_COPY_STATS's log
void og_vita_gl_copy_stats_frame(uint64_t frame) {
  if (!copy_stats()) {
    return;
  }
  if (frame % 60 == 0 && !g_copy_frame.empty()) {
    std::vector<std::pair<std::string, CopyStats>> rows(g_copy_frame.begin(), g_copy_frame.end());
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) { return a.second.bytes > b.second.bytes; });
    uint64_t total = 0, used = 0, draws = 0;
    std::string top;
    for (auto& [name, st] : rows) {
      total += st.bytes;
      used += st.used;
      draws += st.draws;
      if (st.bytes >= 256 * 1024) {
        top += fmt::format(" {} {:.1f} MB ({:.1f} used)/{}", name, st.bytes / 1048576.0,
                           st.used / 1048576.0, st.draws);
      }
    }
    lg::info(
        "[vita] vertex copies in frame {}: {:.1f} MB ({:.1f} MB of vertices drawn) in {} "
        "draws:{}",
        frame, total / 1048576.0, used / 1048576.0, draws, top);
    std::string uploads;
    for (auto& [name, u] : g_uploads) {
      uploads += fmt::format(" {} {}x/{:.1f} MB", name, u.first, u.second / 1048576.0);
    }
    if (!uploads.empty()) {
      lg::info("[vita] uploads of 128 KB or more in the last 60 frames:{}", uploads);
    }
    g_uploads.clear();
  }
  g_copy_frame.clear();
}

#ifndef GL_CONSTANT_COLOR
#define GL_CONSTANT_COLOR 0x8001
#define GL_ONE_MINUS_CONSTANT_COLOR 0x8002
#define GL_CONSTANT_ALPHA 0x8003
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#endif

// Constant blend colors (vitagl_compat.h): the factors asked for, and the constant, resolved to
// factors sce_gxm has whenever either changes.
namespace {
GLenum g_blend[4] = {GL_ONE, GL_ZERO, GL_ONE, GL_ZERO};
GLfloat g_blend_color[4] = {0, 0, 0, 0};

GLenum resolve_factor(GLenum f, bool alpha_channel) {
  // the constant's value for this factor: its alpha, or (for a color factor) its red, as the
  // renderers only use gray constants
  float c;
  bool one_minus;
  switch (f) {
    case GL_CONSTANT_COLOR:
      c = alpha_channel ? g_blend_color[3] : g_blend_color[0];
      one_minus = false;
      break;
    case GL_ONE_MINUS_CONSTANT_COLOR:
      c = alpha_channel ? g_blend_color[3] : g_blend_color[0];
      one_minus = true;
      break;
    case GL_CONSTANT_ALPHA:
      c = g_blend_color[3];
      one_minus = false;
      break;
    case GL_ONE_MINUS_CONSTANT_ALPHA:
      c = g_blend_color[3];
      one_minus = true;
      break;
    default:
      return f;
  }
  if (c >= 0.99f) {
    return one_minus ? GL_ZERO : GL_ONE;
  }
  if (c <= 0.01f) {
    return one_minus ? GL_ONE : GL_ZERO;
  }
  return one_minus ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA;
}

void apply_blend() {
  glBlendFuncSeparate(resolve_factor(g_blend[0], false), resolve_factor(g_blend[1], false),
                      resolve_factor(g_blend[2], true), resolve_factor(g_blend[3], true));
}
}  // namespace

void og_vita_blend_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  g_blend_color[0] = r;
  g_blend_color[1] = g;
  g_blend_color[2] = b;
  g_blend_color[3] = a;
  for (GLenum f : g_blend) {
    if (f >= GL_CONSTANT_COLOR && f <= GL_ONE_MINUS_CONSTANT_ALPHA) {
      apply_blend();
      return;
    }
  }
}

void og_vita_blend_func_separate(GLenum src_rgb, GLenum dst_rgb, GLenum src_a, GLenum dst_a) {
  g_blend[0] = src_rgb;
  g_blend[1] = dst_rgb;
  g_blend[2] = src_a;
  g_blend[3] = dst_a;
  apply_blend();
}

#endif
