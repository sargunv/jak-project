#pragma once

/*!
 * @file vita_glsl.h
 * Turns the renderer's GLSL (written for GLSL 4.10 and GLSL ES 3.20, see Shader.cpp) into the
 * GLSL ES 1.00 style that vitaGL's GLSL to Cg translator reads, for the PS Vita.
 *
 * vitaGL finds attributes, varyings and the fragment output by their GLSL ES 1.00 keywords
 * (attribute, varying, gl_FragColor), and the Vita's GPU has only float attributes and varyings.
 * So this rewrites the declarations, and prelude_vita.glsl defines macros for the rest. Plain C++
 * with no other dependencies: vita/tools/glsl-translate builds it on the desktop to check the
 * shaders without a Vita.
 */

#include <string>
#include <utility>
#include <vector>

struct VitaShaderSource {
  std::string source;
  // (location, name) of each vertex attribute, for glBindAttribLocation before linking
  std::vector<std::pair<int, std::string>> attributes;
};

VitaShaderSource vita_shader_source(const std::string& prelude,
                                    const std::string& source,
                                    bool vertex);
