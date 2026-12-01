/*!
 * goal2c: checks the C that goal2c generates against goalc's own code.
 * From jak-vita (https://github.com/Diegoio68/jak-vita, ISC), by Diego and contributors. The
 * cases in test/goal2c/ are jak-vita's.
 *
 * Goal2CTests:
 * 1. Starts the real runtime with the engine loaded, as WithGameTests does.
 * 2. Translates engine files with (asm-file ... :goal2c ...).
 * 3. math.gc: compiles the C with the build's C compiler and test/goal2c/harness.c, runs the cases
 *    of test/goal2c/math_cases.txt in the harness and in the runtime (goalc's code), and compares
 *    the results bit for bit. The C follows the edge cases of goalc's backend for this machine
 *    (G2C_SEM_ARM64 on arm64).
 * 4. The other files: their C must compile cleanly, and their cases (test/goal2c/<obj>_cases.gc)
 *    run in the runtime give the reference output.
 *
 * Goal2CMixedTests (arm64 only, where mixed mode is ported): the same runtime with
 * GOAL2C_LIB, so those files run in C, must print exactly the reference output.
 *
 * goal2c's LLVM IR (goalc/c_backend/LLVMBackend.h) gets the same checks: math.gc's IR in the
 * harness, every file's IR must compile, and Goal2LLMixedTests runs the cases with the files built
 * from their IR instead of their C. The IR builds with the same compiler, which must be a clang.
 *
 * Outputs go to out/goal2c/jak1-test/. Skipped without a C compiler.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "common/util/FileUtil.h"

#include "game/goal2c/goal2c_jak1.h"
#include "game/runtime.h"
#include "goalc/c_backend/LLVMNarrow.h"
#include "goalc/compiler/Compiler.h"
#include "gtest/gtest.h"
#include "test/goalc/framework/test_runner.h"

#include "fmt/format.h"

#ifndef GOAL2C_TEST_CC
#define GOAL2C_TEST_CC "cc"
#endif
#ifndef GOAL2C_TEST_SYSROOT
#define GOAL2C_TEST_SYSROOT ""
#endif

namespace {

fs::path out_dir() {
  return file_util::get_jak_project_dir() / "out" / "goal2c" / "jak1-test";
}

fs::path runtime_dir() {
  return file_util::get_jak_project_dir() / "goalc" / "c_backend" / "runtime";
}

//! The C compiler command, with the build's macOS SDK (the default one may not link) and the
//! edge cases of goalc's backend for this machine.
std::string cc() {
  std::string cmd = fmt::format("\"{}\" -std=c11", GOAL2C_TEST_CC);
  if (std::string(GOAL2C_TEST_SYSROOT).size()) {
    cmd += fmt::format(" -isysroot \"{}\"", GOAL2C_TEST_SYSROOT);
  }
#if defined(__aarch64__)
  cmd += " -DG2C_SEM_ARM64";
#endif
  return cmd;
}

bool have_cc() {
#ifdef _WIN32
  return false;
#else
  return std::system((cc() + " --version > /dev/null 2>&1").c_str()) == 0;
#endif
}

std::string run_capture(const std::string& cmd);

//! The same compiler for goal2c's LLVM IR (a clang), optimizing as the C.
std::string ll_cc() {
  return fmt::format("\"{}\" -O2 -Werror -Wno-override-module", GOAL2C_TEST_CC);
}

//! Can the C compiler build LLVM IR (is it a clang)? The IR's checks are skipped otherwise.
bool have_ll_cc() {
#ifdef _WIN32
  return false;
#else
  static const bool ok =
      run_capture(fmt::format("\"{}\" --version 2>&1", GOAL2C_TEST_CC)).find("clang") !=
      std::string::npos;
  return ok;
#endif
}

struct Case {
  std::string fn;
  std::string kind;                    // int | float | bool
  std::vector<u64> args;               // GOAL register values
  std::vector<std::string> goal_args;  // the same arguments as GOAL expressions
  std::string text;                    // the original line, for messages
};

std::vector<Case> load_cases(const fs::path& path) {
  std::vector<Case> cases;
  std::istringstream in(file_util::read_text_file(path));
  std::string line;
  while (std::getline(in, line)) {
    // "#" is a comment only at the start of a line (integral? has a "?")
    auto content = line.rfind('#', 0) == 0 ? std::string() : line;
    if (content.find_first_not_of(" \t\r") == std::string::npos) {
      continue;
    }
    std::istringstream ls(content);
    Case c;
    c.text = content;
    ls >> c.fn >> c.kind;
    std::string tok;
    while (ls >> tok) {
      if (tok.rfind("i:", 0) == 0) {
        s64 v = std::stoll(tok.substr(2));
        c.args.push_back((u64)v);
        c.goal_args.push_back(std::to_string(v));
      } else if (tok.rfind("f:", 0) == 0) {
        float f = std::stof(tok.substr(2));
        u32 bits;
        memcpy(&bits, &f, 4);
        c.args.push_back(bits);
        c.goal_args.push_back(fmt::format("(the-as float #x{:x})", bits));
      } else {
        throw std::runtime_error("bad argument: " + tok);
      }
    }
    cases.push_back(c);
  }
  return cases;
}

//! Runs a command and returns its standard output.
std::string run_capture(const std::string& cmd) {
  std::string out;
#ifndef _WIN32
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) {
    return out;
  }
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), p)) > 0) {
    out.append(buf, n);
  }
  pclose(p);
#else
  (void)cmd;
#endif
  return out;
}

//! Normalizes a result by its kind, for comparison.
u64 normalize(const std::string& kind, u64 raw, u64 sym_t, u64 sym_f, bool* ok) {
  *ok = true;
  if (kind == "float") {
    return raw & 0xffffffffULL;
  } else if (kind == "bool") {
    if (raw == sym_t) {
      return 1;
    }
    if (raw == sym_f) {
      return 0;
    }
    *ok = false;
    return raw;
  }
  return raw;
}

//! Runs the cases in the runtime (whatever each symbol holds: goalc's code, or C in mixed mode)
//! and returns each value. pc-rand is really random: it's replaced with the deterministic
//! sequence the harness uses (counter * 7919).
std::vector<std::optional<u64>> run_cases_in_runtime(Compiler& compiler,
                                                     const std::vector<Case>& cases) {
  compiler.run_test_from_string(
      "(define *g2c-saved-pc-rand* pc-rand)\n"
      "(define *g2c-pc-rand-counter* 0)\n"
      "(set! pc-rand (the-as (function int) (lambda () (set! *g2c-pc-rand-counter* (+ "
      "*g2c-pc-rand-counter* 1)) (* *g2c-pc-rand-counter* 7919))))\n");
  std::string goal_prog = "(begin\n";
  for (size_t i = 0; i < cases.size(); i++) {
    auto& c = cases[i];
    std::string call = "(" + c.fn;
    for (auto& a : c.goal_args) {
      call += " " + a;
    }
    call += ")";
    std::string value =
        c.kind == "bool" ? fmt::format("(if {} 1 0)", call) : fmt::format("(the-as int {})", call);
    goal_prog += fmt::format("  (format #t \"G2C ~D ~D~%\" {} {})\n", i, value);
  }
  goal_prog += "  0)\n";
  auto msgs = compiler.run_test_from_string(goal_prog);
  compiler.run_test_from_string("(set! pc-rand *g2c-saved-pc-rand*)");
  std::string text;
  for (auto& m : msgs) {
    text += m;
  }
  std::vector<std::optional<u64>> result(cases.size());
  std::istringstream rs(text);
  std::string tag;
  while (rs >> tag) {
    if (tag != "G2C") {
      continue;
    }
    size_t idx;
    s64 v;
    rs >> idx >> v;
    if (idx < cases.size()) {
      result[idx] = (u64)v;
    }
  }
  return result;
}

//! inspect on fixed values: uses static strings from the debug segment and calls format (a C
//! function of the kernel) from the inspect method.
std::string run_inspect_in_runtime(Compiler& compiler) {
  auto msgs = compiler.run_test_from_string(
      "(begin (inspect (the-as rgba #x04030201)) (inspect (the-as rgba #xff80407f)) 0)");
  std::string text;
  for (auto& m : msgs) {
    text += m;
  }
  return text;
}

std::string join_output(const std::vector<std::string>& msgs) {
  std::string text;
  for (auto& m : msgs) {
    text += m;
  }
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

//! Runs a case file (test/goal2c/<name>_cases.gc) in the runtime, after the common prelude and
//! followed by restoring pc-rand. Returns the text output.
std::string run_cases_file(Compiler& compiler, const std::string& name) {
  const auto dir = file_util::get_jak_project_dir() / "test" / "goal2c";
  std::string src = file_util::read_text_file(dir / "cases_prelude.gc") + "\n" +
                    file_util::read_text_file(dir / (name + "_cases.gc")) + "\n" +
                    "(set! pc-rand *g2c-saved-pc-rand*)\n";
  return join_output(compiler.run_test_from_string(src, "g2c-" + name + "-cases"));
}

//! Files checked with cases: object, GOAL source, and a text that must be in the output.
struct Goal2CFile {
  const char* obj;
  const char* src;
  const char* marker;
};
const Goal2CFile kGameFiles[] = {
    {"vector", "goal_src/jak1/engine/math/vector.gc", "\"cross\" "},
    {"matrix", "goal_src/jak1/engine/math/matrix.gc", "\"4x4-inverse\" "},
    {"transform", "goal_src/jak1/engine/math/transform.gc", "\"matrix-calc\" "},
    {"quaternion", "goal_src/jak1/engine/math/quaternion.gc", "\"slerp\" "},
    {"trigonometry", "goal_src/jak1/engine/math/trigonometry.gc", "\"atan\" "},
    {"euler", "goal_src/jak1/engine/math/euler.gc", "\"eul->matrix\" "},
    {"geometry", "goal_src/jak1/engine/geometry/geometry.gc", "\"flatten\" "},
    {"bounding-box", "goal_src/jak1/engine/geometry/bounding-box.gc", "\"add-box\" "},
    {"cylinder", "goal_src/jak1/engine/geometry/cylinder.gc", "\"capsule-1\" "},
    {"collide-func", "goal_src/jak1/engine/collide/collide-func.gc", "\"ray-sphere\" "},
    {"vector-h", "goal_src/jak1/engine/math/vector-h.gc", "\"dot4-vu\" "},
    {"transformq", "goal_src/jak1/engine/math/transformq.gc", "\"matrix<-world-trans\" "},
    {"res", "goal_src/jak1/engine/entity/res.gc", "\"lookup-interp\" "},
};

//! Translates the file, checks that its C compiles cleanly and keeps goalc's reference output
//! (the cases run with goalc's code) in <out>/<obj>_reference.txt.
void transpile_and_reference(Compiler& compiler, const Goal2CFile& f) {
  const auto c_file = out_dir() / (std::string(f.obj) + ".c");
  const auto ll_file = out_dir() / (std::string(f.obj) + ".ll");
  compiler.run_front_end_on_string(fmt::format("(asm-file \"{}\" :goal2c \"{}\" :goal2ll \"{}\")",
                                               f.src, c_file.string(), ll_file.string()));
  ASSERT_TRUE(fs::exists(c_file));
  ASSERT_TRUE(fs::exists(ll_file));
  // and the IR must compile, in its three variants
  for (const char* variant : {"", "-mixed", "-gpr32"}) {
    if (!have_ll_cc()) {
      break;
    }
    auto ll = out_dir() / (std::string(f.obj) + variant + ".ll");
    auto ll_out = run_capture(fmt::format("{} -c -x ir \"{}\" -o \"{}\" 2>&1; echo EXIT=$?",
                                          ll_cc(), ll.string(), ll.string() + ".check.o"));
    EXPECT_NE(ll_out.find("EXIT=0"), std::string::npos) << ll << "\n" << ll_out;
  }
  // the C must compile cleanly (also as Vita code, without mixed mode)
  auto out =
      run_capture(fmt::format("{} -O2 -Wall -Wextra -Werror -c -I\"{}\" \"{}\" -o \"{}\" "
                              "2>&1; echo EXIT=$?",
                              cc(), runtime_dir().string(), c_file.string(),
                              (out_dir() / (std::string(f.obj) + "_check.o")).string()));
  EXPECT_NE(out.find("EXIT=0"), std::string::npos) << out;

  auto ref = run_cases_file(compiler, f.obj);
  EXPECT_NE(ref.find(f.marker), std::string::npos) << ref;
  file_util::write_text_file(out_dir() / (std::string(f.obj) + "_reference.txt"), ref);
}

}  // namespace

class Goal2CTests : public ::testing::Test {
 public:
  static void SetUpTestSuite() {
    file_util::create_dir_if_needed(out_dir());
    shared = std::make_unique<Shared>();
    shared->compiler.run_test_no_load("test/goalc/source_templates/with_game/test-build-game.gc");
    shared->runtime_thread = std::thread(GoalTest::runtime_with_kernel_jak1);
    shared->compiler.run_test_from_file("test/goalc/source_templates/with_game/test-load-game.gc");
    shared->compiler.run_test_from_string("(set! *use-old-listener-print* #t)");
  }
  static void TearDownTestSuite() {
    shared->compiler.shutdown_target();
    shared->runtime_thread.join();
    shared.reset();
  }
  void SetUp() override {
    if (!have_cc()) {
      GTEST_SKIP() << "no C compiler (" << GOAL2C_TEST_CC << ")";
    }
  }

  struct Shared {
    Shared() : compiler(GameVersion::Jak1, emitter::kNativeInstructionSet) {}
    std::thread runtime_thread;
    Compiler compiler;
  };
  static std::unique_ptr<Shared> shared;
};

std::unique_ptr<Goal2CTests::Shared> Goal2CTests::shared;

TEST_F(Goal2CTests, Math) {
  const auto c_file = out_dir() / "math.c";

  const auto ll_file = out_dir() / "math.ll";

  // 1) translate, to C and to LLVM IR
  shared->compiler.run_front_end_on_string(
      fmt::format("(asm-file \"goal_src/jak1/engine/math/math.gc\" :goal2c \"{}\" :goal2ll \"{}\")",
                  c_file.string(), ll_file.string()));
  ASSERT_TRUE(fs::exists(c_file));
  ASSERT_TRUE(fs::exists(ll_file));

  // 2) build the harness, with 64-bit GPRs (the real ones), once with the C and once with the IR
  const auto exe = (out_dir() / "math_harness").string();
  const auto harness_c =
      (file_util::get_jak_project_dir() / "test" / "goal2c" / "harness.c").string();
  auto cmd = fmt::format(
      "{} -O2 -Wall -Wextra -Werror -I\"{}\" -DG2C_TABLE=g2c_math_funcs -DG2C_LINK=g2c_math_link "
      "\"{}\" \"{}\" -o \"{}\" 2>&1; echo EXIT=$?",
      cc(), runtime_dir().string(), harness_c, c_file.string(), exe);
  auto built = run_capture(cmd);
  ASSERT_NE(built.find("EXIT=0"), std::string::npos) << cmd << "\n" << built;
  const auto ll_exe = (out_dir() / "math_harness_ll").string();
  const auto ll_obj = (out_dir() / "math.ll.harness.o").string();
  std::vector<std::pair<const char*, std::string>> harnesses = {{"goal2c", exe}};
  if (have_ll_cc()) {
    harnesses.emplace_back("goal2ll", ll_exe);
  }
  cmd = fmt::format(
      "{} -c -x ir \"{}\" -o \"{}\" && {} -O2 -Wall -Wextra -Werror -I\"{}\" "
      "-DG2C_TABLE=g2c_math_funcs -DG2C_LINK=g2c_math_link \"{}\" \"{}\" -o \"{}\" 2>&1; "
      "echo EXIT=$?",
      ll_cc(), ll_file.string(), ll_obj, cc(), runtime_dir().string(), harness_c, ll_obj, ll_exe);
  if (have_ll_cc()) {
    built = run_capture(cmd);
    ASSERT_NE(built.find("EXIT=0"), std::string::npos) << cmd << "\n" << built;
  }

  // 3) cases
  auto cases = load_cases(file_util::get_jak_project_dir() / "test" / "goal2c" / "math_cases.txt");
  ASSERT_FALSE(cases.empty());
  std::string harness_in;
  for (auto& c : cases) {
    harness_in += c.fn;
    for (auto a : c.args) {
      harness_in += fmt::format(" {:x}", a);
    }
    harness_in += "\n";
  }
  const auto in_file = out_dir() / "math_cases.in";
  file_util::write_text_file(in_file, harness_in);

  // 4) reference: the same in the runtime, with goalc's code
  auto ref = run_cases_in_runtime(shared->compiler, cases);
  for (size_t i = 0; i < cases.size(); i++) {
    EXPECT_TRUE(ref[i].has_value()) << "no goalc reference for case " << i << ": " << cases[i].text;
  }

  // 5) run the harnesses and compare
  for (const auto& [label, harness] : harnesses) {
    auto out = run_capture(fmt::format("\"{}\" < \"{}\"", harness, in_file.string()));
    std::istringstream hs(out);
    std::string line;
    u64 sym_t = 0, sym_f = 0;
    size_t idx = 0;
    int mismatches = 0;
    while (std::getline(hs, line)) {
      std::istringstream ls(line);
      std::string tag;
      ls >> tag;
      if (tag == "SYM") {
        std::string name, addr;
        ls >> name >> addr;
        (name == "#t" ? sym_t : sym_f) = std::stoull(addr, nullptr, 16);
      } else if (tag == "RET" && idx < cases.size()) {
        std::string hex;
        ls >> hex;
        bool ok;
        auto& c = cases[idx];
        u64 got = normalize(c.kind, std::stoull(hex, nullptr, 16), sym_t, sym_f, &ok);
        u64 want = ref[idx].value_or(0);
        if (c.kind == "float") {
          want &= 0xffffffffULL;
        }
        if (!ok || !ref[idx] || got != want) {
          mismatches++;
          ADD_FAILURE() << fmt::format("case {}: '{}' goalc={:#x} {}={:#x}", idx, c.text, want,
                                       label, got);
        }
        idx++;
      } else if (tag == "ERR") {
        ADD_FAILURE() << "harness: " << line;
        idx++;
      }
    }
    EXPECT_EQ(idx, cases.size()) << harness << " didn't answer every case";
    lg::print("[{}] math: {} cases, {} differ\n", label, cases.size(), mismatches);
  }

  // 6) reference for Goal2CMixedTests (the same runtime with the functions in C)
  std::string ref_txt;
  for (size_t i = 0; i < cases.size(); i++) {
    ref_txt += fmt::format("{} {}\n", i, ref[i] ? std::to_string((s64)*ref[i]) : "-");
  }
  file_util::write_text_file(out_dir() / "math_reference.txt", ref_txt);
  auto inspect_out = run_inspect_in_runtime(shared->compiler);
  EXPECT_NE(inspect_out.find("rgba"), std::string::npos) << inspect_out;
  file_util::write_text_file(out_dir() / "math_inspect_reference.txt", inspect_out);
}

TEST_F(Goal2CTests, Vector) {
  transpile_and_reference(shared->compiler, kGameFiles[0]);
}
TEST_F(Goal2CTests, Matrix) {
  transpile_and_reference(shared->compiler, kGameFiles[1]);
}
TEST_F(Goal2CTests, Transform) {
  transpile_and_reference(shared->compiler, kGameFiles[2]);
}
TEST_F(Goal2CTests, Quaternion) {
  transpile_and_reference(shared->compiler, kGameFiles[3]);
}
TEST_F(Goal2CTests, Trigonometry) {
  transpile_and_reference(shared->compiler, kGameFiles[4]);
}
TEST_F(Goal2CTests, Euler) {
  transpile_and_reference(shared->compiler, kGameFiles[5]);
}
TEST_F(Goal2CTests, Geometry) {
  transpile_and_reference(shared->compiler, kGameFiles[6]);
}
TEST_F(Goal2CTests, BoundingBox) {
  transpile_and_reference(shared->compiler, kGameFiles[7]);
}
TEST_F(Goal2CTests, Cylinder) {
  transpile_and_reference(shared->compiler, kGameFiles[8]);
}
TEST_F(Goal2CTests, CollideFunc) {
  transpile_and_reference(shared->compiler, kGameFiles[9]);
}
TEST_F(Goal2CTests, VectorH) {
  transpile_and_reference(shared->compiler, kGameFiles[10]);
}
TEST_F(Goal2CTests, Transformq) {
  transpile_and_reference(shared->compiler, kGameFiles[11]);
}
TEST_F(Goal2CTests, Res) {
  transpile_and_reference(shared->compiler, kGameFiles[12]);
}

/*!
 * The real runtime in mixed mode: it loads the goal2c library (GOAL2C_LIB) and, when the files
 * above link, replaces goalc's code with C. The same cases run from GOAL (test code compiled by
 * goalc, calling the C functions, which call back into the runtime) and must print exactly what
 * they printed with goalc's code. Needs Goal2CTests first, which writes the C and the references.
 */
template <bool kLLVM>
class MixedFixture : public ::testing::Test {
 public:
  static void SetUpTestSuite() {
#if defined(__aarch64__) && !defined(_WIN32)
    if (!have_cc() || (kLLVM && !have_ll_cc())) {
      return;
    }
    // Goal2LLMixedTests: the files built from goal2c's LLVM IR (<obj>-mixed.ll) instead
    lib_path =
        (out_dir() / (kLLVM ? "libgoal2c_jak1_test_ll.so" : "libgoal2c_jak1_test.so")).string();
    auto cmd = fmt::format(
        "python3 \"{}\" --dir \"{}\" --out \"{}\" --cc \"{}\"{} 2>&1; echo EXIT=$?",
        (file_util::get_jak_project_dir() / "goalc" / "c_backend" / "tools" / "build_pc_lib.py")
            .string(),
        out_dir().string(), lib_path, GOAL2C_TEST_CC, kLLVM ? " --llvm" : "");
    lib_build_output = run_capture(cmd);
    setenv("GOAL2C_LIB", lib_path.c_str(), 1);
    shared = std::make_unique<Goal2CTests::Shared>();
    shared->compiler.run_test_no_load("test/goalc/source_templates/with_game/test-build-game.gc");
    shared->runtime_thread = std::thread(GoalTest::runtime_with_kernel_jak1);
    shared->compiler.run_test_from_file("test/goalc/source_templates/with_game/test-load-game.gc");
    shared->compiler.run_test_from_string("(set! *use-old-listener-print* #t)");
#endif
  }
  static void TearDownTestSuite() {
    if (shared) {
      shared->compiler.shutdown_target();
      shared->runtime_thread.join();
      shared.reset();
    }
#ifndef _WIN32
    unsetenv("GOAL2C_LIB");
#endif
  }
  void SetUp() override {
#if !defined(__aarch64__) || defined(_WIN32)
    GTEST_SKIP() << "mixed mode is only ported to arm64";
#else
    if (!shared) {
      GTEST_SKIP() << "no C compiler (" << GOAL2C_TEST_CC << "), or for LLVM IR no clang";
    }
#endif
  }
  static std::unique_ptr<Goal2CTests::Shared> shared;
  static std::string lib_path;
  static std::string lib_build_output;
};

template <bool kLLVM>
std::unique_ptr<Goal2CTests::Shared> MixedFixture<kLLVM>::shared;
template <bool kLLVM>
std::string MixedFixture<kLLVM>::lib_path;
template <bool kLLVM>
std::string MixedFixture<kLLVM>::lib_build_output;

class Goal2CMixedTests : public MixedFixture<false> {};
class Goal2LLMixedTests : public MixedFixture<true> {};

namespace {
void math_in_game(Compiler& compiler, const std::string& lib_build_output) {
  ASSERT_NE(lib_build_output.find("EXIT=0"), std::string::npos) << lib_build_output;
  ASSERT_TRUE(fs::exists(out_dir() / "math_reference.txt")) << "run Goal2CTests.Math first";

  // the object goal2c translated is the one the game loads
  EXPECT_EQ(file_util::read_binary_file(out_dir() / "math.c.o"),
            file_util::read_binary_file(file_util::get_jak_project_dir() / "out" / "jak1" / "obj" /
                                        "math.o"));
  // every function of math is in C (the test runtime loads the debug segment)
  EXPECT_EQ(goal2c_runtime::replaced_functions("math"), 19);

  auto cases = load_cases(file_util::get_jak_project_dir() / "test" / "goal2c" / "math_cases.txt");
  std::vector<std::string> ref(cases.size());
  {
    std::istringstream rs(file_util::read_text_file(out_dir() / "math_reference.txt"));
    size_t idx;
    std::string v;
    while (rs >> idx >> v) {
      if (idx < ref.size()) {
        ref[idx] = v;
      }
    }
  }
  auto got = run_cases_in_runtime(compiler, cases);
  int bad = 0;
  for (size_t i = 0; i < cases.size(); i++) {
    std::string g = got[i] ? std::to_string((s64)*got[i]) : "-";
    if (g != ref[i] || g == "-") {
      bad++;
      ADD_FAILURE() << fmt::format("case {}: '{}' goalc={} game-with-goal2c={}", i, cases[i].text,
                                   ref[i], g);
    }
  }
  lg::print("[goal2c] mixed mode: {} cases in the game, {} differ\n", cases.size(), bad);

  auto inspect_out = join_output({run_inspect_in_runtime(compiler)});
  EXPECT_EQ(inspect_out,
            join_output({file_util::read_text_file(out_dir() / "math_inspect_reference.txt")}));
}
}  // namespace

TEST_F(Goal2CMixedTests, MathInGame) {
  math_in_game(shared->compiler, lib_build_output);
}
TEST_F(Goal2LLMixedTests, MathInGame) {
  math_in_game(shared->compiler, lib_build_output);
}

namespace {
//! The file in the game in mixed mode: object identical to the translated one, functions
//! installed in C, and the same cases with the same output, line by line, as with goalc's code.
void compare_in_game(Compiler& compiler, const std::string& lib_build_output, const Goal2CFile& f) {
  const std::string obj = f.obj;
  ASSERT_NE(lib_build_output.find("EXIT=0"), std::string::npos) << lib_build_output;
  ASSERT_TRUE(fs::exists(out_dir() / (obj + "_reference.txt")))
      << "run Goal2CTests first (it writes the reference of " << obj << ")";
  EXPECT_EQ(file_util::read_binary_file(out_dir() / (obj + ".c.o")),
            file_util::read_binary_file(file_util::get_jak_project_dir() / "out" / "jak1" / "obj" /
                                        (obj + ".o")));
  int replaced = goal2c_runtime::replaced_functions(obj.c_str());
  EXPECT_GT(replaced, 0);

  auto got = run_cases_file(compiler, obj);
  auto ref = join_output({file_util::read_text_file(out_dir() / (obj + "_reference.txt"))});
  std::istringstream gs(got), rs(ref);
  std::string gl, rl;
  int line = 0, bad = 0;
  while (true) {
    bool g_ok = (bool)std::getline(gs, gl);
    bool r_ok = (bool)std::getline(rs, rl);
    if (!g_ok && !r_ok) {
      break;
    }
    line++;
    if (gl != rl || g_ok != r_ok) {
      bad++;
      ADD_FAILURE() << fmt::format("{} line {}: goalc='{}' game-with-goal2c='{}'", obj, line, rl,
                                   gl);
    }
  }
  lg::print("[goal2c] {} in the game: {} functions in C, {} lines compared, {} differ\n", obj,
            replaced, line, bad);
}
}  // namespace

TEST_F(Goal2CMixedTests, VectorInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[0]);
}
TEST_F(Goal2CMixedTests, MatrixInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[1]);
}
TEST_F(Goal2CMixedTests, TransformInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[2]);
}
TEST_F(Goal2CMixedTests, QuaternionInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[3]);
}
TEST_F(Goal2CMixedTests, TrigonometryInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[4]);
}
TEST_F(Goal2CMixedTests, EulerInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[5]);
}
TEST_F(Goal2CMixedTests, GeometryInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[6]);
}
TEST_F(Goal2CMixedTests, BoundingBoxInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[7]);
}
TEST_F(Goal2CMixedTests, CylinderInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[8]);
}
TEST_F(Goal2CMixedTests, CollideFuncInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[9]);
}
TEST_F(Goal2CMixedTests, VectorHInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[10]);
}
TEST_F(Goal2CMixedTests, TransformqInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[11]);
}
TEST_F(Goal2CMixedTests, ResInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[12]);
}

TEST_F(Goal2LLMixedTests, VectorInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[0]);
}
TEST_F(Goal2LLMixedTests, MatrixInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[1]);
}
TEST_F(Goal2LLMixedTests, TransformInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[2]);
}
TEST_F(Goal2LLMixedTests, QuaternionInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[3]);
}
TEST_F(Goal2LLMixedTests, TrigonometryInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[4]);
}
TEST_F(Goal2LLMixedTests, EulerInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[5]);
}
TEST_F(Goal2LLMixedTests, GeometryInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[6]);
}
TEST_F(Goal2LLMixedTests, BoundingBoxInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[7]);
}
TEST_F(Goal2LLMixedTests, CylinderInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[8]);
}
TEST_F(Goal2LLMixedTests, CollideFuncInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[9]);
}
TEST_F(Goal2LLMixedTests, VectorHInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[10]);
}
TEST_F(Goal2LLMixedTests, TransformqInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[11]);
}
TEST_F(Goal2LLMixedTests, ResInGame) {
  compare_in_game(shared->compiler, lib_build_output, kGameFiles[12]);
}

/*!
 * goal2ll's narrowing (goalc/c_backend/LLVMNarrow.h) on small IR: which registers it keeps in 32
 * bits, and how it rewrites their loads and stores. The game-wide checks are
 * desktop:goal2c-suite --narrow 1 and the Vita's replays.
 */
namespace {
struct Narrowed {
  std::map<int, u8> kinds;
  std::vector<std::string> lines;
};

Narrowed narrow_text(const std::string& text,
                     std::set<int> candidates,
                     bool ptr32 = false,
                     std::map<int, u8> assumed = {}) {
  Narrowed r;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty()) {
      r.lines.push_back(line);
    }
  }
  goal2c::NarrowInput input;
  input.lines = &r.lines;
  input.candidates = std::move(candidates);
  input.ptr32 = ptr32;
  input.assumed = std::move(assumed);
  r.kinds = goal2c::narrow_registers(input);
  return r;
}
}  // namespace

TEST(Goal2LLNarrow, SignExtendedLoads) {
  // %v0 only ever holds sign-extended 32-bit values: kept in i32, read back with sext
  auto r = narrow_text(R"(store i64 zeroinitializer, ptr %v0
%t0 = load i32, ptr %p, align 1
%t1 = sext i32 %t0 to i64
store i64 %t1, ptr %v0
%t2 = load i64, ptr %v0
%t3 = icmp slt i64 %t2, 10
ret i64 %t2)",
                       {0});
  ASSERT_EQ(r.kinds.size(), 1u);
  EXPECT_EQ(r.kinds[0], goal2c::kNarrowS);
  EXPECT_EQ(r.lines[0], "store i32 0, ptr %v0");
  EXPECT_EQ(r.lines[3], "%n0 = trunc i64 %t1 to i32");
  EXPECT_EQ(r.lines[4], "store i32 %n0, ptr %v0");
  EXPECT_EQ(r.lines[5], "%t2.n = load i32, ptr %v0");
  EXPECT_EQ(r.lines[6], "%t2 = sext i32 %t2.n to i64");
}

TEST(Goal2LLNarrow, ZeroExtendedAndMixed) {
  // zero-extended loads and a small constant: zext; a sign-extended value with them: neither
  auto r = narrow_text(R"(%t0 = load i32, ptr %p, align 1
%t1 = zext i32 %t0 to i64
store i64 %t1, ptr %v0
store i64 16, ptr %v0
%t2 = load i32, ptr %q, align 1
%t3 = sext i32 %t2 to i64
store i64 %t1, ptr %v1
store i64 %t3, ptr %v1
%t4 = load i64, ptr %v0
%t5 = load i64, ptr %v1
%t6 = icmp eq i64 %t4, %t5
ret i64 %t5)",
                       {0, 1});
  ASSERT_EQ(r.kinds.count(0), 1u);
  EXPECT_EQ(r.kinds[0], goal2c::kNarrowZ);
  EXPECT_EQ(r.kinds.count(1), 0u);
}

TEST(Goal2LLNarrow, OnlyLowBitsUsed) {
  // a 64-bit sum whose upper half nothing reads (a 32-bit store) is kept in 32 bits; one that a
  // compare or a right shift reads isn't
  auto r = narrow_text(R"(store i64 %a0, ptr %v0
%t0 = load i64, ptr %v0
%t1 = add i64 %t0, %a1
store i64 %t1, ptr %v1
%t2 = load i64, ptr %v1
%t3 = trunc i64 %t2 to i32
store i32 %t3, ptr %p, align 1
store i64 %t1, ptr %v2
%t4 = load i64, ptr %v2
%t5 = lshr i64 %t4, 4
%t6 = trunc i64 %t5 to i32
store i32 %t6, ptr %p, align 1
ret i64 0)",
                       {0, 1, 2});
  EXPECT_EQ(r.kinds.count(1), 1u);
  EXPECT_EQ(r.kinds.count(2), 0u);
  // %v0 feeds %v2 through the add, so its upper half is needed too
  EXPECT_EQ(r.kinds.count(0), 0u);
}

TEST(Goal2LLNarrow, AddressesWith32BitPointers) {
  // an address computed in 64 bits needs its upper half on a 64-bit desktop (goal2c's stack
  // addresses are C stack - GOAL memory), not on the Vita
  const char* text = R"(store i64 %a0, ptr %v0
%t0 = load i64, ptr %v0
%t1 = add i64 %t0, 16
%t2 = getelementptr i8, ptr %mem, i64 %t1
%t3 = load float, ptr %t2, align 1
ret i64 0)";
  EXPECT_EQ(narrow_text(text, {0}, false).kinds.count(0), 0u);
  EXPECT_EQ(narrow_text(text, {0}, true).kinds.count(0), 1u);
}

TEST(Goal2LLNarrow, AddressTakenAndAssumed) {
  // a register whose address is taken stays; an assumed type pins a class the values don't prove
  auto r = narrow_text(
      R"(store i64 %a0, ptr %v0
%t0 = ptrtoint ptr %v0 to i64
store i64 %a1, ptr %v1
%t1 = load i64, ptr %v1
%t2 = icmp eq i64 %t1, 0
ret i64 %t1)",
      {0, 1}, true,
      {{0, goal2c::kNarrowS | goal2c::kNarrowZ}, {1, goal2c::kNarrowS | goal2c::kNarrowZ}});
  EXPECT_EQ(r.kinds.count(0), 0u);
  ASSERT_EQ(r.kinds.count(1), 1u);
  EXPECT_EQ(r.kinds[1], goal2c::kNarrowZ);
}

TEST(Goal2LLNarrow, QueryClasses) {
  // what typed calls ask before passing a pointer-like argument in 32 bits: a zero-extended load
  // and a stack address (masked with uintptr_t's maximum, 32 bits on the Vita) are proven; a
  // handle (pid << 32 | pointer) isn't, nor is a register whose address is taken
  std::vector<std::string> lines = {
      "%t0 = load i32, ptr %p, align 1",
      "%t1 = zext i32 %t0 to i64",
      "store i64 %t1, ptr %v0",
      "%t2 = load i64, ptr %v0",
      "%t3 = and i64 %a0, ptrtoint (ptr inttoptr (i64 -1 to ptr) to i64)",
      "%t4 = shl i64 %a1, 32",
      "%t5 = or i64 %t4, %t1",
      "store i64 %t1, ptr %v1",
      "%t6 = ptrtoint ptr %v1 to i64",
      "%t7 = load i64, ptr %v1",
      "ret i64 %t2",
  };
  std::vector<u8> classes;
  goal2c::NarrowInput input;
  input.lines = &lines;
  input.candidates = {0, 1};
  input.ptr32 = true;
  input.query = {"%t2", "%t3", "%t5", "%t7", "16"};
  input.query_classes = &classes;
  input.taken_unknown = true;
  goal2c::narrow_registers(input);
  ASSERT_EQ(classes.size(), 5u);
  EXPECT_TRUE(classes[0] & goal2c::kNarrowZ);
  EXPECT_TRUE(classes[1] & goal2c::kNarrowZ);
  EXPECT_FALSE(classes[2] & goal2c::kNarrowZ);
  EXPECT_FALSE(classes[3] & goal2c::kNarrowZ);
  EXPECT_TRUE(classes[4] & goal2c::kNarrowZ);
}

TEST(Goal2LLNarrow, MasksAndShifts) {
  // (logand x #xffff) needs only x's low bits; a shift right by 32 of anything is zero-extended
  auto r = narrow_text(R"(store i64 %a0, ptr %v0
%t0 = load i64, ptr %v0
%t1 = and i64 %t0, 65535
store i64 %t1, ptr %v1
%t2 = load i64, ptr %v1
%t3 = icmp eq i64 %t2, 3
store i64 %a1, ptr %v2
%t4 = load i64, ptr %v2
%t5 = lshr i64 %t4, 32
store i64 %t5, ptr %v3
%t6 = load i64, ptr %v3
%t7 = icmp eq i64 %t6, %t2
ret i64 %t6)",
                       {0, 1, 2, 3});
  EXPECT_EQ(r.kinds.count(0), 1u);  // by use
  ASSERT_EQ(r.kinds.count(1), 1u);
  EXPECT_EQ(r.kinds[1], goal2c::kNarrowS);  // [0, 65535]: sign and zero extension agree
  EXPECT_EQ(r.kinds.count(2), 0u);
  ASSERT_EQ(r.kinds.count(3), 1u);
  EXPECT_EQ(r.kinds[3], goal2c::kNarrowZ);
}
