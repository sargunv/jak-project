#include "vita_glsl.h"

#include <regex>
#include <sstream>

namespace {

const std::regex& integer_type() {
  static const std::regex re("^(int|uint|[iu]vec[234])$");
  return re;
}

// The Vita's attributes and varyings are floats: integer ones become floats of the same width.
std::string float_type(const std::string& type) {
  if (type == "int" || type == "uint") {
    return "float";
  }
  static const std::regex vector_type("^[iu]vec([234])$");
  std::smatch m;
  if (std::regex_match(type, m, vector_type)) {
    return "vec" + m[1].str();
  }
  return type;
}

// Unsigned integers become signed ones (prelude_vita.glsl), which is the same for the small
// values the shaders use.
std::string signed_type(const std::string& type) {
  if (type == "uint") {
    return "int";
  }
  if (type.size() == 5 && type.rfind("uvec", 0) == 0) {
    return "ivec" + type.substr(4);
  }
  return type;
}

// An integer that the shader reads from a float attribute or varying: the float one gets the
// og_ prefix, and main() starts by converting it to the integer with the original name.
struct IntegerInput {
  std::string type;
  std::string name;
  bool round;    // varyings are interpolated, so round them
  float scale;   // normalized 8 or 16-bit attributes: 255 or 65535
};

// The declaration's comment says how wide an integer attribute is ("// u8" or "// u16").
// vitagl_compat.h reads those normalized: sce_gxm's unnormalized integer formats become
// Vulkan's USCALED formats in Vita3K, which MoltenVK (macOS) can't use.
float attribute_scale(const std::string& comment) {
  static const std::regex width(R"(//\s*(u8|u16)\b)");
  std::smatch m;
  if (std::regex_search(comment, m, width)) {
    return m[1].str() == "u8" ? 255.f : 65535.f;
  }
  return 1.f;
}

}  // namespace

VitaShaderSource vita_shader_source(const std::string& prelude,
                                    const std::string& source,
                                    bool vertex) {
  VitaShaderSource result;

  static const std::regex version_line(R"(^\s*#version\b.*$)");
  // layout (location = 0) in vec3 position_in;
  static const std::regex attribute(
      R"(^\s*layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s+(\w+)\s+(\w+)\s*;(.*)$)");
  // [flat|NOPERSPECTIVE] out vec4 fragment_color;  (vertex)
  // [flat|NOPERSPECTIVE] in vec4 fragment_color;   (fragment)
  static const std::regex vertex_varying(
      R"(^\s*(?:flat\s+|NOPERSPECTIVE\s+|smooth\s+)*out\s+(\w+)\s+(\w+)\s*;(.*)$)");
  static const std::regex fragment_varying(
      R"(^\s*(?:flat\s+|NOPERSPECTIVE\s+|smooth\s+)*in\s+(\w+)\s+(\w+)\s*;(.*)$)");
  // [layout (location = 0)] out vec4 color;  (fragment)
  static const std::regex fragment_output(
      R"(^\s*(?:layout\s*\([^)]*\)\s*)?out\s+vec4\s+(\w+)\s*;(.*)$)");

  // 1u -> 1: GLSL ES 1.00 has no unsigned literals
  static const std::regex unsigned_literal(R"(\b(0[xX][0-9a-fA-F]+|[0-9]+)[uU]\b)");
  static const std::regex main_start(R"(\bvoid\s+main\s*\(\s*(void)?\s*\)\s*\{)");

  std::vector<IntegerInput> integer_inputs;
  std::vector<IntegerInput> integer_outputs;
  // declare an input, converting integers as above
  auto declare = [&](const char* keyword, const std::string& type, const std::string& name,
                     bool round, bool is_input, float scale = 1.f) {
    std::string decl_name = name;
    std::string extra;
    if (is_input && std::regex_match(type, integer_type())) {
      decl_name = "og_" + name;
      integer_inputs.push_back({signed_type(type), name, round, scale});
      extra = " " + signed_type(type) + " " + name + ";";
    }
    return std::string(keyword) + " " + float_type(type) + " " + decl_name + ";" + extra;
  };

  std::ostringstream out;
  std::istringstream in(source);
  std::string line;
  bool replaced_version = false;
  std::smatch m;
  while (std::getline(in, line)) {
    if (!replaced_version && std::regex_match(line, version_line)) {
      out << prelude << "\n";
      replaced_version = true;
      continue;
    }
    if (vertex) {
      if (std::regex_match(line, m, attribute)) {
        auto decl =
            declare("attribute", m[2].str(), m[3].str(), false, true, attribute_scale(m[4].str()));
        bool renamed = std::regex_match(m[2].str(), integer_type());
        result.attributes.emplace_back(std::stoi(m[1].str()),
                                       (renamed ? "og_" : "") + m[3].str());
        out << decl << m[4].str() << "\n";
        continue;
      }
      if (std::regex_match(line, m, vertex_varying)) {
        if (std::regex_match(m[1].str(), integer_type())) {
          // An integer output: the shader writes the integer, and main() ends by copying it to the
          // float varying og_<name>, the name the fragment shader reads (see below).
          integer_outputs.push_back({signed_type(m[1].str()), m[2].str(), false, 1.f});
          out << "varying " << float_type(m[1].str()) << " og_" << m[2].str() << "; "
              << signed_type(m[1].str()) << " " << m[2].str() << ";" << m[3].str() << "\n";
        } else {
          out << declare("varying", m[1].str(), m[2].str(), false, false) << m[3].str() << "\n";
        }
        continue;
      }
    } else {
      if (std::regex_match(line, m, fragment_output)) {
        out << "#define " << m[1].str() << " gl_FragColor" << m[2].str() << "\n";
        continue;
      }
      if (std::regex_match(line, m, fragment_varying)) {
        out << declare("varying", m[1].str(), m[2].str(), true, true) << m[3].str() << "\n";
        continue;
      }
    }
    out << line << "\n";
  }
  result.source = std::regex_replace(out.str(), unsigned_literal, "$1");

  if (!integer_inputs.empty()) {
    std::string prologue;
    for (auto& input : integer_inputs) {
      std::string value = "og_" + input.name;
      if (input.scale != 1.f) {
        value = "floor(" + value + " * " + (input.scale == 255.f ? "255.0" : "65535.0") + " + 0.5)";
      } else if (input.round) {
        value = "floor(" + value + " + 0.5)";
      }
      prologue += "\n  " + input.name + " = " + input.type + "(" + value + ");";
    }
    std::smatch main_match;
    if (std::regex_search(result.source, main_match, main_start)) {
      auto pos = main_match.position(0) + main_match.length(0);
      result.source.insert(pos, prologue);
    }
  }

  if (!integer_outputs.empty()) {
    // find main()'s closing brace
    std::smatch main_match;
    if (std::regex_search(result.source, main_match, main_start)) {
      size_t pos = main_match.position(0) + main_match.length(0);
      int depth = 1;
      while (pos < result.source.size() && depth > 0) {
        if (result.source[pos] == '{') {
          depth++;
        } else if (result.source[pos] == '}') {
          depth--;
        }
        pos++;
      }
      std::string epilogue;
      for (auto& output : integer_outputs) {
        epilogue += "  og_" + output.name + " = " + float_type(output.type) + "(" + output.name +
                    ");\n";
      }
      // before the closing brace (main() of these shaders has no early return)
      result.source.insert(pos - 1, epilogue);
    }
  }

  if (!replaced_version) {
    result.source = prelude + "\n" + result.source;
  }
  return result;
}
