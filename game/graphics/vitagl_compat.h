#pragma once

/*!
 * @file vitagl_compat.h
 * Stand-ins for the OpenGL features that the renderer uses and vitaGL (the PS Vita's OpenGL,
 * roughly OpenGL ES 2 with some of ES 3) lacks. Include through game/graphics/gl.h. Like
 * gles_compat.h for Android; what these can't do is listed in docs/vita/ROADMAP.md.
 */

#ifndef __vita__
#error "vitagl_compat.h is only for the PS Vita"
#endif

#include <cstdint>
#include <cstdio>
#include <string>
#include <vitaGL.h>

// The Vita's textures are at most 4096 texels wide, and the renderer's 1D textures are up to 8192
// (time of day palettes). A 1D texture is a 2D texture 128 texels wide and 64 high, with the
// texels in rows. prelude_vita.glsl's TEXEL_FETCH_1D reads them that way.
constexpr int OG_VITA_1D_ROW = 128;
constexpr int OG_VITA_1D_ROWS = 64;
#define GL_TEXTURE_1D GL_TEXTURE_2D

inline int og_vita_bytes_per_texel(GLenum format, GLenum type) {
  int channels = format == GL_RGBA ? 4 : format == GL_RGB ? 3 : 1;
  int size = (type == GL_FLOAT) ? 4 : 1;
  return channels * size;
}

inline void og_glTexImage1D(GLenum target,
                            GLint level,
                            GLint internal_format,
                            GLsizei width,
                            GLint border,
                            GLenum format,
                            GLenum type,
                            const void* pixels) {
  if (width > OG_VITA_1D_ROW * OG_VITA_1D_ROWS) {
    fprintf(stderr, "glTexImage1D: %d texels is more than the Vita's 1D textures hold\n", width);
  }
  glTexImage2D(target, level, internal_format, OG_VITA_1D_ROW, OG_VITA_1D_ROWS, border, format,
               type, nullptr);
  if (pixels) {
    const int bpp = og_vita_bytes_per_texel(format, type);
    const auto* data = static_cast<const uint8_t*>(pixels);
    for (int start = 0; start < width; start += OG_VITA_1D_ROW) {
      int count = width - start < OG_VITA_1D_ROW ? width - start : OG_VITA_1D_ROW;
      glTexSubImage2D(target, level, 0, start / OG_VITA_1D_ROW, count, 1, format, type,
                      data + start * bpp);
    }
  }
}
#define glTexImage1D og_glTexImage1D

inline void og_glTexSubImage1D(GLenum target,
                               GLint level,
                               GLint xoffset,
                               GLsizei width,
                               GLenum format,
                               GLenum type,
                               const void* pixels) {
  const int bpp = og_vita_bytes_per_texel(format, type);
  const auto* data = static_cast<const uint8_t*>(pixels);
  int i = 0;
  while (i < width) {
    int x = (xoffset + i) % OG_VITA_1D_ROW;
    int y = (xoffset + i) / OG_VITA_1D_ROW;
    int count = OG_VITA_1D_ROW - x;
    if (count > width - i) {
      count = width - i;
    }
    glTexSubImage2D(target, level, x, y, count, 1, format, type, data + i * bpp);
    i += count;
  }
}
#define glTexSubImage1D og_glTexSubImage1D

// The Vita is little-endian, so the reversed packed format is GL_UNSIGNED_BYTE's byte order. The
// unreversed one only allocates textures without data.
#define GL_UNSIGNED_INT_8_8_8_8_REV GL_UNSIGNED_BYTE
#define GL_UNSIGNED_INT_8_8_8_8 GL_UNSIGNED_BYTE

// The Vita has 16 texture units. The renderer's highest, 20 (direct_basic_textured's tex_T20),
// becomes 15, and Shader.cpp gives the shader's tex_T20 unit 15.
#define GL_TEXTURE20 (GL_TEXTURE0 + 15)
constexpr int OG_VITA_TEXTURE20_UNIT = 15;

// sce_gxm has no primitive restart: draws whose indices hold UINT32_MAX are drawn as triangle
// lists (og_vita_draw_elements, vitagl_compat.cpp), as if restart were always on. The renderers
// never turn it off.
#ifndef GL_PRIMITIVE_RESTART
#define GL_PRIMITIVE_RESTART 0x8F9D
#endif
inline void og_glPrimitiveRestartIndex(GLuint) {}
#define glPrimitiveRestartIndex og_glPrimitiveRestartIndex
// and turning it on or off is a no-op (vitaGL would set GL_INVALID_ENUM), as is debug output.
#ifndef GL_DEBUG_OUTPUT
#define GL_DEBUG_OUTPUT 0x92E0
#endif
inline void og_glEnable(GLenum cap) {
  if (cap != GL_PRIMITIVE_RESTART && cap != GL_DEBUG_OUTPUT) {
    glEnable(cap);
  }
}
inline void og_glDisable(GLenum cap) {
  if (cap != GL_PRIMITIVE_RESTART && cap != GL_DEBUG_OUTPUT) {
    glDisable(cap);
  }
}
#define glEnable og_glEnable
#define glDisable og_glDisable

// Integer attributes: sce_gxm reads 8 and 16-bit integers into float inputs, which is what the
// Vita's shaders take. They're read normalized, and the shaders scale them back (vita_glsl.cpp,
// from the "// u8" or "// u16" on the declaration): unnormalized ones become Vulkan's USCALED
// formats in Vita3K, which MoltenVK can't use. There are no 32-bit integer attributes.
inline void og_glVertexAttribIPointer(GLuint index,
                                      GLint size,
                                      GLenum type,
                                      GLsizei stride,
                                      const void* pointer) {
  if (type == GL_INT || type == GL_UNSIGNED_INT) {
    fprintf(stderr, "glVertexAttribIPointer: no 32-bit integer attributes on the Vita\n");
  }
  const bool normalized = type == GL_UNSIGNED_BYTE || type == GL_UNSIGNED_SHORT;
  glVertexAttribPointer(index, size, type, normalized ? GL_TRUE : GL_FALSE, stride, pointer);
}
#define glVertexAttribIPointer og_glVertexAttribIPointer

// Unsigned integer uniforms are signed ones in the Vita's shaders (prelude_vita.glsl).
#define glUniform1ui(location, v) glUniform1i(location, (GLint)(v))
#define glUniform1uiv(location, count, v) glUniform1iv(location, count, (const GLint*)(v))

// sce_gxm has no constant blend color. Blends that use one (the PS2's fixed alpha in
// DirectRenderer and Generic2, background_common's 0.5 blend) are drawn with the nearest factors
// sce_gxm has (vitagl_compat.cpp): exact when the constant is 0 or 1, the usual fixed alpha
// (0x80), otherwise the source's alpha. TODO: the shaders could output the constant as alpha.
#ifndef GL_CONSTANT_COLOR
#define GL_CONSTANT_COLOR 0x8001
#define GL_ONE_MINUS_CONSTANT_COLOR 0x8002
#define GL_CONSTANT_ALPHA 0x8003
#define GL_ONE_MINUS_CONSTANT_ALPHA 0x8004
#endif
void og_vita_blend_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void og_vita_blend_func_separate(GLenum src_rgb, GLenum dst_rgb, GLenum src_a, GLenum dst_a);
#define glBlendColor og_vita_blend_color
#define glBlendFuncSeparate og_vita_blend_func_separate
#define glBlendFunc(src, dst) og_vita_blend_func_separate(src, dst, src, dst)

// One color attachment per framebuffer.
inline void og_glDrawBuffers(GLsizei, const GLenum*) {}
#define glDrawBuffers og_glDrawBuffers

#define glColorMaski(index, r, g, b, a) glColorMask(r, g, b, a)

#ifndef GL_COLOR
#define GL_COLOR 0x1800
#endif
inline void og_glClearBufferfv(GLenum buffer, GLint, const GLfloat* value) {
  if (buffer == GL_COLOR) {
    glClearColor(value[0], value[1], value[2], value[3]);
    glClear(GL_COLOR_BUFFER_BIT);
  }
}
#define glClearBufferfv og_glClearBufferfv

// No multisampled textures or renderbuffers through vitaGL: the Vita build renders without MSAA.
#ifndef GL_TEXTURE_2D_MULTISAMPLE
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#endif
inline void og_glTexImage2DMultisample(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean) {
  fprintf(stderr, "glTexImage2DMultisample: no multisampled textures on the Vita\n");
}
#define glTexImage2DMultisample og_glTexImage2DMultisample
inline void og_glRenderbufferStorageMultisample(GLenum target,
                                                GLsizei,
                                                GLenum internal_format,
                                                GLsizei width,
                                                GLsizei height) {
  glRenderbufferStorage(target, internal_format, width, height);
}
#define glRenderbufferStorageMultisample og_glRenderbufferStorageMultisample

// Texture readbacks are debug features.
#ifndef GL_TEXTURE_WIDTH
#define GL_TEXTURE_WIDTH 0x1000
#define GL_TEXTURE_HEIGHT 0x1001
#endif
inline void og_glGetTexLevelParameteriv(GLenum, GLint, GLenum, GLint* params) {
  *params = 0;
}
#define glGetTexLevelParameteriv og_glGetTexLevelParameteriv
inline void og_glGetTexImage(GLenum, GLint, GLenum, GLenum, void*) {
  fprintf(stderr, "glGetTexImage: no texture readback on the Vita\n");
}
#define glGetTexImage og_glGetTexImage

// Debug output
#ifndef GLAPIENTRY
#define GLAPIENTRY
#endif
#define GL_DEBUG_SOURCE_API 0x8246
#define GL_DEBUG_TYPE_OTHER 0x8251
#define GL_DEBUG_TYPE_PERFORMANCE 0x8250
#define GL_DEBUG_SEVERITY_HIGH 0x9146
#define GL_DEBUG_SEVERITY_MEDIUM 0x9147
#define GL_DEBUG_SEVERITY_LOW 0x9148
#define GL_DEBUG_SEVERITY_NOTIFICATION 0x826B
typedef void (*GLDEBUGPROC)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar*, const void*);
inline void og_glDebugMessageCallback(GLDEBUGPROC, const void*) {}
#define glDebugMessageCallback og_glDebugMessageCallback
inline void og_glDebugMessageControl(GLenum, GLenum, GLenum, GLsizei, const GLuint*, GLboolean) {}
#define glDebugMessageControl og_glDebugMessageControl

// Enums the renderer names that vitaGL doesn't define. Using them is a GL error on the Vita.
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8 0x84FA
#endif
#define GL_FRAMEBUFFER_UNDEFINED 0x8219
#ifndef GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT
#define GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT 0x8CD6
#endif
#define GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER 0x8CDB
#define GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER 0x8CDC
#ifndef GL_FRAMEBUFFER_UNSUPPORTED
#define GL_FRAMEBUFFER_UNSUPPORTED 0x8CDD
#endif
#define GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE 0x8D56
#define GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS 0x8DA8
#define GL_INT_2_10_10_10_REV 0x8D9F
#define GL_MAX_TEXTURE_MAX_ANISOTROPY 0x84FF
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE
#define GL_READ_BUFFER 0x0C02
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 0x8A34

// What vitaGL can't do, as no-ops instead of GL errors:
// - GL_TEXTURE_MAX_LEVEL (a texture's mip count follows what's uploaded),
// - depth textures (GlowRenderer's probes of the depth buffer; TODO: glow sprites aren't tested
//   against depth on the Vita).
// And 10-bit normals (etie's), which sce_gxm lacks: read as two unsigned 16-bit halves, which
// etie.vert unpacks.
inline void og_glTexParameteri(GLenum target, GLenum pname, GLint param) {
  if (pname != GL_TEXTURE_MAX_LEVEL) {
    glTexParameteri(target, pname, param);
  }
}
#define glTexParameteri og_glTexParameteri
inline void og_glFramebufferTexture2D(GLenum target,
                                      GLenum attachment,
                                      GLenum textarget,
                                      GLuint texture,
                                      GLint level) {
  if (attachment != GL_DEPTH_ATTACHMENT && attachment != GL_DEPTH_STENCIL_ATTACHMENT) {
    glFramebufferTexture2D(target, attachment, textarget, texture, level);
  }
}
#define glFramebufferTexture2D og_glFramebufferTexture2D
inline void og_glVertexAttribPointer(GLuint index,
                                     GLint size,
                                     GLenum type,
                                     GLboolean normalized,
                                     GLsizei stride,
                                     const void* pointer) {
  if (type == GL_INT_2_10_10_10_REV) {
    // normalized, like the integer attributes above (the shader scales them back by 65535)
    glVertexAttribPointer(index, 2, GL_UNSIGNED_SHORT, GL_TRUE, stride, pointer);
  } else {
    glVertexAttribPointer(index, size, type, normalized, stride, pointer);
  }
}
#define glVertexAttribPointer og_glVertexAttribPointer

// Queries vitaGL doesn't answer, which would leave the renderer's variables uninitialized.
// Uniform buffer views (merc's bones) can start at any 16-byte vector.
inline void og_glGetIntegerv(GLenum pname, GLint* data) {
  if (pname == GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT) {
    *data = 16;
    return;
  }
  glGetIntegerv(pname, data);
}
#define glGetIntegerv og_glGetIntegerv

// OG_VITA_GL_TRACE: log the calls that hand vitaGL memory, to find what crashes (the app defines
// og_vita_gl_trace).
#ifdef OG_VITA_GL_TRACE
void og_vita_gl_trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#define OG_VITA_TRACE(...) og_vita_gl_trace(__VA_ARGS__)
#else
#define OG_VITA_TRACE(...)
#endif

// What the renderer has handed vitaGL (vitagl_compat.cpp), for the memory log: buffers by usage,
// and textures' first levels (mipmaps add a third).
void og_vita_gl_memory(size_t* static_buffers, size_t* stream_buffers, size_t* textures);
// and where vitaGL put the buffers: video memory, newlib's heap (its fallback), its main memory
// pools
void og_vita_gl_buffer_places(size_t* video, size_t* heap, size_t* pools);
void og_vita_count_texture(size_t bytes);
// The renderers' per-frame buffer uploads (vitagl_compat.cpp): at each frame's end, and the most
// in a frame since the last take, with that frame's biggest renderer in top
void og_vita_upload_frame_end();
// the stream buffers' bytes by the renderer that made them, biggest first
std::string og_vita_stream_buffers_by_renderer();
uint64_t og_vita_take_upload_peak(std::string* top);
// and where vitaGL put the bound 2D texture (after each of its glTexImage2D)
void og_vita_place_texture();
void og_vita_gl_texture_places(size_t* video, size_t* heap, size_t* pools);
// Deletes only names that were made and not deleted yet (vitagl_compat.cpp).
void og_vita_gen_buffers(GLsizei n, GLuint* buffers);
void og_vita_gen_textures(GLsizei n, GLuint* textures);
void og_vita_delete_buffers(GLsizei n, const GLuint* buffers);
void og_vita_delete_textures(GLsizei n, const GLuint* textures);
#define glGenBuffers og_vita_gen_buffers
#define glGenTextures og_vita_gen_textures
#define glDeleteBuffers og_vita_delete_buffers
#define glDeleteTextures og_vita_delete_textures

// Render targets: 24-bit RGB ones become RGBA, which sce_gxm draws to everywhere and Vita3K's
// Vulkan renderer handles on macOS (it crashes on RGB ones).
inline void og_glTexImage2D(GLenum target,
                            GLint level,
                            GLint internal_format,
                            GLsizei width,
                            GLsizei height,
                            GLint border,
                            GLenum format,
                            GLenum type,
                            const void* pixels) {
  OG_VITA_TRACE("glTexImage2D %dx%d level %d format 0x%x type 0x%x data %p", width, height, level,
                format, type, pixels);
  if (!pixels && format == GL_RGB) {
    internal_format = GL_RGBA;
    format = GL_RGBA;
  }
  if (format == GL_DEPTH_STENCIL) {
    return;  // no depth textures (above)
  }
  if (level == 0) {
    const size_t texels = (size_t)width * height;
    og_vita_count_texture(internal_format == GL_COMPRESSED_RGBA_S3TC_DXT5_EXT ? texels
                          : internal_format == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
                              ? texels / 2
                              : texels * og_vita_bytes_per_texel(format, type));
  }
  glTexImage2D(target, level, internal_format, width, height, border, format, type, pixels);
  if (target == GL_TEXTURE_2D) {
    og_vita_place_texture();  // again for each mipmap: vitaGL may move the texture to add it
  }
}
#define glTexImage2D og_glTexImage2D

// Buffer uploads and indexed draws (vitagl_compat.cpp): empty ones are skipped, since vitaGL hands
// them to sce_gxm as they are, and element buffers are tracked for primitive restart.
void og_vita_buffer_data(GLenum target, GLsizeiptr size, const void* data, GLenum usage);
void og_vita_buffer_sub_data(GLenum target, GLintptr offset, GLsizeiptr size, const void* data);
// glBufferData of the bound element buffer, uploaded each frame, whose indices stay where they are
// instead of in a copy: data must keep them, unchanged, until the buffer's next upload or its
// deletion (Tie3's per-tree index list, made once per frame and drawn from in later buckets of
// the same frame). The copy of a big tree's list was 8 MB of newlib's heap.
void og_vita_buffer_data_borrowed(GLsizeiptr size, const void* data);
void og_vita_draw_elements(GLenum mode, GLsizei count, GLenum type, const void* indices);

// OG_VITA_DRAW_CHECK=1 (vitagl_compat.cpp): before each draw reaches vitaGL, checks what the GPU
// would read outside of: indices past the vertices the bound buffers hold, element and uniform
// buffer ranges past their buffer's end, deleted or empty buffers, deleted textures. Vita3K reads
// such draws without complaint and a Vita's GPU crashes. Each kind of violation is logged once per
// renderer, and frames with violations are counted. og_vita_draw_check_state is -1 until the first
// draw reads the switch, then 0 (off: one load and branch per draw) or 1.
extern int og_vita_draw_check_state;
void og_vita_check_draw(GLenum mode,
                        GLint first,
                        GLsizei count,
                        GLenum type,
                        const void* indices,
                        bool elements,
                        GLsizei instances = 1);
// at each frame's end (vita_display.cpp)
void og_vita_draw_check_frame(uint64_t frame);
// uniform buffer bindings, which the check reads (vitaGL has no query for them)
void og_vita_note_buffer_range(GLenum target,
                               GLuint index,
                               GLuint buffer,
                               GLintptr offset,
                               GLsizeiptr size);
inline void og_glBindBufferRange(GLenum target,
                                 GLuint index,
                                 GLuint buffer,
                                 GLintptr offset,
                                 GLsizeiptr size) {
  og_vita_note_buffer_range(target, index, buffer, offset, size);
  glBindBufferRange(target, index, buffer, offset, size);
}
#define glBindBufferRange og_glBindBufferRange
inline void og_glBindBufferBase(GLenum target, GLuint index, GLuint buffer) {
  og_vita_note_buffer_range(target, index, buffer, 0, -1);
  glBindBufferBase(target, index, buffer);
}
#define glBindBufferBase og_glBindBufferBase
// OG_VITA_COPY_STATS=1: logs what Vita3K copies into its vertex ring, every 60 frames
void og_vita_gl_copy_stats_frame(uint64_t frame);

inline void og_glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
  OG_VITA_TRACE("glBufferData 0x%x %d bytes data %p", target, (int)size, data);
  og_vita_buffer_data(target, size, data, usage);
}
#define glBufferData og_glBufferData
inline void og_glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data) {
  OG_VITA_TRACE("glBufferSubData 0x%x %d bytes at %d", target, (int)size, (int)offset);
  og_vita_buffer_sub_data(target, offset, size, data);
}
#define glBufferSubData og_glBufferSubData
inline void og_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
  OG_VITA_TRACE("glDrawElements mode %d count %d offset %u", (int)mode, (int)count,
                (unsigned)(uintptr_t)indices);
  og_vita_draw_elements(mode, count, type, indices);
}
#define glDrawElements og_glDrawElements
inline void og_glMultiDrawElements(GLenum mode,
                                   const GLsizei* count,
                                   GLenum type,
                                   const void* const* indices,
                                   GLsizei drawcount) {
  for (GLsizei i = 0; i < drawcount; i++) {
    og_glDrawElements(mode, count[i], type, indices[i]);
  }
}
#define glMultiDrawElements og_glMultiDrawElements
inline void og_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
  OG_VITA_TRACE("glDrawArrays mode %d first %d count %d", (int)mode, (int)first, (int)count);
  if (count > 0) {
    if (og_vita_draw_check_state != 0) {
      og_vita_check_draw(mode, first, count, 0, nullptr, false);
    }
    glDrawArrays(mode, first, count);
  }
}
#define glDrawArrays og_glDrawArrays
inline void og_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei instances) {
  if (count > 0 && instances > 0) {
    if (og_vita_draw_check_state != 0) {
      og_vita_check_draw(mode, first, count, 0, nullptr, false, instances);
    }
    glDrawArraysInstanced(mode, first, count, instances);
  }
}
#define glDrawArraysInstanced og_glDrawArraysInstanced
