#version 410 core

layout (location = 0) in float position_in;
layout (location = 1) in int time_of_day_index;  // u16: the Vita reads it normalized
layout (location = 2) in ivec2 uv;  // u8: the Vita reads it normalized
layout (location = 3) in int vi;

uniform vec4 hvdf_offset;
uniform vec4 cam_trans;
uniform mat4 pc_camera;
uniform float fog_constant;
uniform float fog_min;
uniform float fog_max;
uniform SAMPLER_1D tex_T10; // note, sampled in the vertex shader on purpose.
// uniform int decal;
uniform float fog_hack_threshold;

out vec4 fragment_color;
out vec2 tex_coord;
out float fogginess;

void main() {
#ifdef VITA
  // vi is a float there (the Vita has no 32-bit integer attributes), and its shaders can't divide
  // integers: the same with float math, exact below 2^24
  float fvi = float(vi);
  float vz = floor(fvi / 512.0);
  float vx = fvi - vz * 512.0;
#else
  int vx = vi % 512;
  int vz = vi / 512;
#endif

  tex_coord.x = (uv.x == 1) ? 1.f : 0.f;
  tex_coord.y = (uv.y == 1) ? 1.f : 0.f;

  vec3 vert = position_in - cam_trans.xyz;
  vec4 transformed = -pc_camera[3];
  transformed -= pc_camera[0] * (32768.f * float(vx) - cam_trans.x);
  transformed -= pc_camera[1] * (position_in - cam_trans.y);
  transformed -= pc_camera[2] * (32768.f * float(vz) - cam_trans.z);

  fogginess = 255.0 - clamp(-transformed.w + hvdf_offset.w, fog_min, fog_max);

  // scissoring area adjust
  transformed.y *= SCISSOR_ADJUST * HEIGHT_SCALE;
  gl_Position = transformed;

  // time of day lookup
  fragment_color = TEXEL_FETCH_1D(tex_T10, time_of_day_index, 0);
  fragment_color.a = 1.0;
}
