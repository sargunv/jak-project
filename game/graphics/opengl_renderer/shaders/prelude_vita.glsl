// Shader.cpp puts this in place of each shader's #version line on the PS Vita, after
// vita_glsl.cpp has rewritten the declarations in GLSL ES 1.00 style. vitaGL then translates the
// shader to Cg (vita/tools/glsl-translate shows the result). prelude_desktop.glsl and
// prelude_gles.glsl define the same macros for the other builds.
#define VITA 1

#define NOPERSPECTIVE
#define flat

// GLSL 1.30's sampling function names
#define texture texture2D
#define textureLod texture2DLod
#define textureProj texture2DProj

// The Vita's textures are at most 4096 texels wide, and the renderer's 1D textures are up to
// 8192 wide (time of day palettes). On the Vita, a 1D texture is 128 texels wide and 64 high, the
// texels in rows (gles_compat.h), and shaders sample it with sampler2D.
#define SAMPLER_1D sampler2D
#define TEXEL_FETCH_1D(t, i, lod) \
  texture2DLod(t, vec2((mod(float(i), 128.0) + 0.5) / 128.0, (floor(float(i) / 128.0) + 0.5) / 64.0), 0.0)

// Unsigned integers are signed ones on the Vita (vita_glsl.cpp also drops the u of literals).
// The shaders only keep small values in them.
#define uint int
#define uvec2 ivec2
#define uvec3 ivec3
#define uvec4 ivec4

// Layout qualifiers left after vita_glsl.cpp, such as std140 on uniform blocks
#define layout(x)
