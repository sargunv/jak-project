/*
 * glsl-translate: what the PS Vita build does to a shader pair before libshacccg compiles it, on
 * the desktop.
 *
 *   glsl-translate <prelude_vita.glsl> <shader.vert> <shader.frag> <out-prefix>
 *
 * Writes <out-prefix>.vert.glsl and .frag.glsl, the GLSL that Shader.cpp gives vitaGL on the
 * Vita (game/graphics/opengl_renderer/vita_glsl.cpp), and <out-prefix>.vert.cg and .frag.cg, the
 * Cg that vitaGL's translator makes of them. The shaders' placeholders (HEIGHT_SCALE...) must
 * already be filled in.
 *
 * vitaGL (https://github.com/Rinnegatamante/vitaGL, LGPL-3.0) translates GLSL to Cg with text
 * substitutions. With its default VGL_MODE_POSTPONED, glLinkProgram translates the vertex and
 * fragment shader as a pair in VGL_MODE_SHADER_PAIR, which is what this does. It's built from
 * vitaGL's own glsl_utils.c and preprocessor at the commit vita/tools/versions.sh pins, with
 * shared.h standing in for vitaGL's internals. vita/scripts/check-vita-shaders.py builds and runs
 * it.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "game/graphics/opengl_renderer/vita_glsl.h"

extern "C" {
#include "shared.h"
#include "utils/glsl_utils.h"

void vglAddSemanticBinding(const GLchar* varying, GLint index, GLenum type) {
  strcpy(glsl_custom_bindings[glsl_custom_bindings_num].name, varying);
  glsl_custom_bindings[glsl_custom_bindings_num].idx = index;
  glsl_custom_bindings[glsl_custom_bindings_num].type = type;
  glsl_custom_bindings[glsl_custom_bindings_num++].ref_idx = glsl_current_ref_idx;
}
}

static std::string read_file(const char* path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    perror(path);
    exit(1);
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static void write_file(const std::string& path, const std::string& text) {
  std::ofstream f(path, std::ios::binary);
  if (!f) {
    perror(path.c_str());
    exit(1);
  }
  f << text;
}

static char* copy(const std::string& s) {
  char* data = (char*)malloc(s.size() + 1);
  memcpy(data, s.c_str(), s.size() + 1);
  return data;
}

int main(int argc, char** argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: %s <prelude_vita.glsl> <shader.vert> <shader.frag> <out-prefix>\n",
            argv[0]);
    return 2;
  }
  const std::string prelude = read_file(argv[1]);
  const std::string prefix = argv[4];
  auto vert = vita_shader_source(prelude, read_file(argv[2]), true);
  auto frag = vita_shader_source(prelude, read_file(argv[3]), false);
  write_file(prefix + ".vert.glsl", vert.source);
  write_file(prefix + ".frag.glsl", frag.source);

  shader vs = {}, fs = {};
  vs.type = GL_VERTEX_SHADER;
  vs.is_glsl = GL_TRUE;
  vs.source = copy(vert.source);
  vs.size = (uint32_t)vert.source.size();
  fs.type = GL_FRAGMENT_SHADER;
  fs.is_glsl = GL_TRUE;
  fs.source = copy(frag.source);
  fs.size = (uint32_t)frag.source.size();

  // as glLinkProgram does in VGL_MODE_POSTPONED
  glsl_sema_mode = VGL_MODE_SHADER_PAIR;
  glsl_translator_set_process(&vs, &fs);

  write_file(prefix + ".vert.cg", vs.source);
  write_file(prefix + ".frag.cg", fs.source);
  return 0;
}
