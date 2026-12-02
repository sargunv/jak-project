#include "Shader.h"

#include "common/log/log.h"
#include "common/util/Assert.h"
#include "common/util/FileUtil.h"

#include "game/graphics/pipelines/opengl.h"

#ifdef __vita__
#include "game/graphics/opengl_renderer/vita_glsl.h"
#endif

namespace {
// A shader file. The Vita's are in the VPK, at the same path as in the repository.
std::string shader_path(const std::string& name) {
#ifdef __vita__
  return std::string("app0:/") + Shader::shader_folder + name;
#else
  return file_util::get_file_path({Shader::shader_folder, name});
#endif
}
}  // namespace

std::string shader_source_for_context(const std::string& source) {
#ifdef OG_GLES
  constexpr const char* prelude_name = "prelude_gles.glsl";
#else
  constexpr const char* prelude_name = "prelude_desktop.glsl";
#endif
  static const std::string prelude = file_util::read_text_file(shader_path(prelude_name));

  // OpenGL ES requires #version on the first line, so the prelude goes first and the shader's own
  // #version line becomes empty. #line keeps compile errors on the shader file's line numbers.
  auto version = source.find("#version");
  ASSERT_MSG(version != std::string::npos, "shader has no #version line");
  auto line_end = source.find('\n', version);
  auto rest = line_end == std::string::npos ? std::string() : source.substr(line_end);
  return prelude + "\n#line 1\n" + source.substr(0, version) + rest;
}

Shader::Shader(const std::string& shader_name, GameVersion version) : m_name(shader_name) {
  const std::string height_scale = version == GameVersion::Jak1 ? "1.0" : "0.5";
  const std::string scissor_height = version == GameVersion::Jak1 ? "448.0" : "416.0";
  const std::string scissor_adjust = "512.0 / " + scissor_height;

  // read the shader source
  auto vert_src = file_util::read_text_file(shader_path(shader_name + ".vert"));
  auto frag_src = file_util::read_text_file(shader_path(shader_name + ".frag"));

  vert_src = std::regex_replace(vert_src, std::regex("HEIGHT_SCALE"), height_scale);
  vert_src = std::regex_replace(vert_src, std::regex("SCISSOR_HEIGHT"), scissor_height);
  frag_src = std::regex_replace(frag_src, std::regex("SCISSOR_HEIGHT"), scissor_height);
  vert_src = std::regex_replace(vert_src, std::regex("SCISSOR_ADJUST"), "(" + scissor_adjust + ")");

#ifdef __vita__
  // vitaGL reads GLSL ES 1.00 style declarations (vita_glsl.h). It binds attributes by name.
  static const std::string vita_prelude =
      file_util::read_text_file(shader_path("prelude_vita.glsl"));
  auto vita_vert = vita_shader_source(vita_prelude, vert_src, true);
  vert_src = vita_vert.source;
  frag_src = vita_shader_source(vita_prelude, frag_src, false).source;
#else
  vert_src = shader_source_for_context(vert_src);
  frag_src = shader_source_for_context(frag_src);
#endif

  m_vert_shader = glCreateShader(GL_VERTEX_SHADER);
  const char* src = vert_src.c_str();
  glShaderSource(m_vert_shader, 1, &src, nullptr);
  glCompileShader(m_vert_shader);

  constexpr int len = 1024;
  int compile_ok;
  char err[len];

  glGetShaderiv(m_vert_shader, GL_COMPILE_STATUS, &compile_ok);
  if (!compile_ok) {
    glGetShaderInfoLog(m_vert_shader, len, nullptr, err);
    lg::error("Failed to compile vertex shader {}:\n{}", shader_name.c_str(), err);
    m_is_okay = false;
    return;
  }

  m_frag_shader = glCreateShader(GL_FRAGMENT_SHADER);
  src = frag_src.c_str();
  glShaderSource(m_frag_shader, 1, &src, nullptr);
  glCompileShader(m_frag_shader);

  glGetShaderiv(m_frag_shader, GL_COMPILE_STATUS, &compile_ok);
  if (!compile_ok) {
    glGetShaderInfoLog(m_frag_shader, len, nullptr, err);
    lg::error("Failed to compile fragment shader {}:\n{}", shader_name.c_str(), err);
    m_is_okay = false;
    return;
  }

  m_program = glCreateProgram();
  glAttachShader(m_program, m_vert_shader);
  glAttachShader(m_program, m_frag_shader);
#ifdef __vita__
  for (auto& [location, name] : vita_vert.attributes) {
    glBindAttribLocation(m_program, location, name.c_str());
  }
#endif
  glLinkProgram(m_program);

  glGetProgramiv(m_program, GL_LINK_STATUS, &compile_ok);
#ifdef __vita__
  // vitaGL compiles at link time (VGL_MODE_POSTPONED) and keeps libshacccg's messages per shader:
  // warnings when it linked
  for (GLuint shader : {m_vert_shader, m_frag_shader}) {
    GLsizei log_len = 0;
    glGetShaderInfoLog(shader, len, &log_len, err);
    if (log_len > 0) {
      const char* stage = shader == m_vert_shader ? "vertex" : "fragment";
      if (compile_ok) {
        lg::debug("Shader {} ({}):\n{}", shader_name, stage, err);
      } else {
        lg::error("Shader {} ({}):\n{}", shader_name, stage, err);
      }
    }
  }
#endif
  if (!compile_ok) {
    glGetProgramInfoLog(m_program, len, nullptr, err);
    lg::error("Failed to link shader {}:\n{}", shader_name.c_str(), err);
    m_is_okay = false;
    return;
  }

  // uniform samplers must be named matching the texture unit
  glUseProgram(m_program);
  for (int i = 1; i < 30; ++i) {
    std::string uniformName = "tex_T" + std::to_string(i);
    GLint texLoc = glGetUniformLocation(m_program, uniformName.c_str());
    if (texLoc != -1) {
#ifdef __vita__
      // the Vita has 16 texture units (vitagl_compat.h)
      glUniform1i(texLoc, i == 20 ? OG_VITA_TEXTURE20_UNIT : i);
#else
      glUniform1i(texLoc, i);
#endif
    }
  }
  // assuming that the bones uniform block is always using binding point 1
  GLint bonesLoc = glGetUniformBlockIndex(m_program, "ub_bones");
#ifdef __vita__
  // libshacccg names the block by its instance name (merc2.vert)
  if (bonesLoc == -1) {
    bonesLoc = glGetUniformBlockIndex(m_program, "bones");
  }
#endif
  if (bonesLoc != -1) {
    glUniformBlockBinding(m_program, bonesLoc, 1);
  }

  glDeleteShader(m_vert_shader);
  glDeleteShader(m_frag_shader);
  m_is_okay = true;
}

void Shader::activate() const {
  ASSERT(m_is_okay);
  m_activations++;
  glUseProgram(m_program);
}

std::vector<std::pair<std::string, u32>> ShaderLibrary::take_activation_counts() {
  std::vector<std::pair<std::string, u32>> counts;
  for (auto& shader : m_shaders) {
    if (shader.activations()) {
      counts.emplace_back(shader.name(), shader.activations());
      shader.reset_activations();
    }
  }
  return counts;
}

ShaderLibrary::ShaderLibrary(GameVersion version) {
#ifdef __vita__
  // Shaders no renderer draws with, which libshacccg rejects (a switch, collision.vert's
  // arrays): nothing makes a DirectRenderer2 or draws sprite_3d or the multi-unit direct shader,
  // and the collision mesh is a debug view the Vita's loader has no data for. Compiling them
  // failed at every start.
  const auto skipped = [](ShaderId id) {
    return id == ShaderId::DIRECT_BASIC_TEXTURED_MULTI_UNIT || id == ShaderId::SPRITE ||
           id == ShaderId::DIRECT2 || id == ShaderId::COLLISION;
  };
#define OG_SHADER(id, name) \
  if (!skipped(id))         \
  at(id) = {name, version}
#else
#define OG_SHADER(id, name) at(id) = {name, version}
#endif
  at(ShaderId::SOLID_COLOR) = {"solid_color", version};
  at(ShaderId::DIRECT_BASIC) = {"direct_basic", version};
  at(ShaderId::DIRECT_BASIC_TEXTURED) = {"direct_basic_textured", version};
  OG_SHADER(ShaderId::DIRECT_BASIC_TEXTURED_MULTI_UNIT, "direct_basic_textured_multi_unit");
  at(ShaderId::DEBUG_RED) = {"debug_red", version};
  OG_SHADER(ShaderId::SPRITE, "sprite_3d");
  at(ShaderId::SKY) = {"sky", version};
  at(ShaderId::SKY_BLEND) = {"sky_blend", version};
  at(ShaderId::TFRAG3) = {"tfrag3", version};
  at(ShaderId::TFRAG3_NO_TEX) = {"tfrag3_no_tex", version};
  at(ShaderId::SPRITE3) = {"sprite3_3d", version};
  OG_SHADER(ShaderId::DIRECT2, "direct2");
  at(ShaderId::EYE) = {"eye", version};
  at(ShaderId::GENERIC) = {"generic", version};
  at(ShaderId::OCEAN_TEXTURE) = {"ocean_texture", version};
  at(ShaderId::OCEAN_TEXTURE_MIPMAP) = {"ocean_texture_mipmap", version};
  at(ShaderId::OCEAN_COMMON) = {"ocean_common", version};
  at(ShaderId::SHRUB) = {"shrub", version};
  at(ShaderId::SHADOW) = {"shadow", version};
  OG_SHADER(ShaderId::COLLISION, "collision");
  at(ShaderId::MERC2) = {"merc2", version};
  at(ShaderId::SPRITE_DISTORT) = {"sprite_distort", version};
  at(ShaderId::SPRITE_DISTORT_INSTANCED) = {"sprite_distort_instanced", version};
  at(ShaderId::POST_PROCESSING) = {"post_processing", version};
  at(ShaderId::DEPTH_CUE) = {"depth_cue", version};
  at(ShaderId::EMERC) = {"emerc", version};
  at(ShaderId::GLOW_PROBE) = {"glow_probe", version};
  at(ShaderId::GLOW_PROBE_READ) = {"glow_probe_read", version};
  at(ShaderId::GLOW_PROBE_READ_DEBUG) = {"glow_probe_read_debug", version};
  at(ShaderId::GLOW_PROBE_DOWNSAMPLE) = {"glow_probe_downsample", version};
  at(ShaderId::GLOW_DRAW) = {"glow_draw", version};
  at(ShaderId::ETIE_BASE) = {"etie_base", version};
  at(ShaderId::ETIE) = {"etie", version};
  at(ShaderId::SHADOW2) = {"shadow2", version};
  at(ShaderId::TEX_ANIM) = {"tex_anim", version};
  at(ShaderId::GLOW_DEPTH_COPY) = {"glow_depth_copy", version};
  at(ShaderId::GLOW_PROBE_ON_GRID) = {"glow_probe_on_grid", version};
  at(ShaderId::HFRAG) = {"hfrag", version};
  at(ShaderId::HFRAG_MONTAGE) = {"hfrag_montage", version};
  at(ShaderId::PLAIN_TEXTURE) = {"plain_texture", version};
  at(ShaderId::TIE_WIND) = {"tie_wind", version};
  at(ShaderId::SIMPLE_TEXTURE) = {"simple_texture", version};
  at(ShaderId::SLOW_TIME) = {"slow_time", version};
  at(ShaderId::OCEAN_ENVMAP) = {"ocean_envmap", version};
  at(ShaderId::OCEAN_ENVMAP_HAZE) = {"ocean_envmap_haze", version};

#undef OG_SHADER

  for (int i = 0; i < (int)ShaderId::MAX_SHADERS; i++) {
#ifdef __vita__
    if (skipped((ShaderId)i)) {
      continue;
    }
#endif
    ASSERT_MSG(m_shaders[i].okay(), "error compiling shader");
  }
}
