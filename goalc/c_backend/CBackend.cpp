/*!
 * @file CBackend.cpp
 * goal2c: goalc's IR -> C. See CBackend.h. From jak-vita (ISC), by Diego and contributors.
 *
 * Each instruction follows the semantics of goalc's backend (IR.cpp), the reference it's
 * validated against (test/goal2c). Where that backend does something that would be undefined in
 * C (division by zero, out-of-range floats, shifts >= 64), the C uses goal2c_rt.h's helpers.
 */
#include "CBackend.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "common/goal_constants.h"
#include "common/link_types.h"

#include "goalc/compiler/Env.h"
#include "goalc/compiler/IR.h"
#include "goalc/compiler/StaticObject.h"
#include "goalc/emitter/Register.h"

#include "fmt/format.h"

namespace goal2c {

namespace {

class Unsupported : public std::runtime_error {
 public:
  explicit Unsupported(const std::string& what) : std::runtime_error(what) {}
};

[[noreturn]] void unsupported(const std::string& what) {
  throw Unsupported(what);
}

//! The registers with a GOAL meaning of their own, for the backend that compiled the IR.
struct SpecialRegs {
  emitter::Register pp, sp, st, off, exec;
};
SpecialRegs special_regs(emitter::InstructionSet isa) {
  const auto& info = emitter::reg_info(isa);
  return {info.get_process_reg(), info.get_stack_reg(), info.get_st_reg(), info.get_offset_reg(),
          info.get_exec_base_reg()};
}

std::string escape_c_comment(std::string s) {
  // bytes outside ASCII (Jak 2's strings have the game's own encoding) as \xNN, so the C file
  // is valid UTF-8
  std::string ascii;
  for (unsigned char c : s) {
    if (c >= 0x80 || (c < 0x20 && c != '\t')) {
      ascii += fmt::format("\\x{:02x}", c);
    } else {
      ascii += (char)c;
    }
  }
  s = std::move(ascii);
  // neither "*/" (it would end the comment) nor "/*" (gcc warns about nested comments)
  for (const char* bad : {"*/", "/*"}) {
    size_t pos = 0;
    while ((pos = s.find(bad, pos)) != std::string::npos) {
      s.replace(pos, 2, std::string(1, bad[0]) + " " + bad[1]);
    }
  }
  return s;
}

std::string hex64(u64 v) {
  return fmt::format("0x{:x}ULL", v);
}

}  // namespace

std::string mangle(const std::string& goal_name) {
  std::string out = "g2c_";
  for (char c : goal_name) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      out.push_back(c);
    } else if (c == '-') {
      out.push_back('_');
    } else if (c == '?') {
      out += "_P";
    } else if (c == '!') {
      out += "_X";
    } else {
      out += fmt::format("_{:02X}", (unsigned)(u8)c);
    }
  }
  return out;
}

///////////////////////////
// CFunctionWriter
///////////////////////////

CFunctionWriter::CFunctionWriter(const FunctionEnv* env, FileState* file)
    : m_env(env), m_file(file) {
  for (auto& c : const_cast<FunctionEnv*>(env)->constraints()) {
    if (c.contrain_everywhere) {
      m_everywhere[c.ireg.id] = &c;
    }
  }
}

void CFunctionWriter::check_constraints() const {
  // The registers with a meaning of their own (pp, sp, st, off) are only recognized when the
  // constraint covers the whole function (rlet / self). A constraint at one instruction would
  // leave a plain C variable (zero) where GOAL reads the register: better not to translate it.
  for (auto& c : const_cast<FunctionEnv*>(m_env)->constraints()) {
    auto r = c.desired_register;
    auto sr = special_regs(m_file->isa);
    bool special = r == sr.pp || r == sr.sp || r == sr.st || r == sr.off || r == sr.exec;
    if (special && !c.contrain_everywhere) {
      unsupported("constraint to a special register (pp/sp/st/off) at one instruction");
    }
  }
}

bool CFunctionWriter::is_gpr(const RegVal* rv) const {
  return rv->ireg().reg_class == RegClass::GPR_64;
}

bool CFunctionWriter::is_pp(const RegVal* rv) const {
  if (rv->rlet_constraint().has_value()) {
    return *rv->rlet_constraint() == special_regs(m_file->isa).pp;
  }
  auto it = m_everywhere.find(rv->ireg().id);
  return it != m_everywhere.end() && it->second->desired_register == special_regs(m_file->isa).pp;
}

bool CFunctionWriter::is_float(const RegVal* rv) const {
  return rv->ireg().reg_class == RegClass::FLOAT;
}

std::string CFunctionWriter::ctype(const RegVal* rv) const {
  switch (rv->ireg().reg_class) {
    case RegClass::GPR_64:
      return "g2c_gpr";
    case RegClass::FLOAT:
      return "float";
    case RegClass::INT_128:
    case RegClass::VECTOR_FLOAT:
      return "g2c_q";
    default:
      unsupported("invalid register class");
  }
}

std::string CFunctionWriter::var(const RegVal* rv) {
  std::optional<emitter::Register> constraint = rv->rlet_constraint();
  if (!constraint.has_value()) {
    auto it = m_everywhere.find(rv->ireg().id);
    if (it != m_everywhere.end()) {
      constraint = it->second->desired_register;
    }
  }
  if (constraint.has_value()) {
    // In C an rlet variable is just a variable: which register doesn't matter. Except for the
    // registers with a meaning of their own in GOAL, whose value doesn't exist in the C.
    auto reg = *constraint;
    auto sr = special_regs(m_file->isa);
    if (reg == sr.pp) {
      // pp, the current process (with-pp, and self in behaviors). In C it's the runtime's
      // G2C_PP: reading and writing it reads and writes the register.
      if (!is_gpr(rv)) {
        unsupported("pp in a register that isn't a GPR");
      }
      return "G2C_PP";
    }
    // sp, st and off (the base): GOAL only READS them (the stack check in suspend, with-sp,
    // address math). In C they're read-only expressions: code that wrote them wouldn't compile,
    // which would show right away.
    if (!is_gpr(rv)) {
      unsupported("sp/st/off in a register that isn't a GPR");
    }
    if (reg == sr.sp) {
      // once the kernel's jump code has set sp, sp is that value (see mark_written)
      if (m_sp_written) {
        m_uses_jr = true;
        return "g2c_jr_sp";
      }
      return "G2C_SP_REG";  // the current C frame: on the same stack as the process
    }
    if (reg == sr.exec) {
      // arm64's executable view of GOAL memory: in C a function's address is its GOAL address
      return "((g2c_gpr)0)";
    }
    if (emitter::reg_info(m_file->isa).get_info(reg).name == "x30") {
      // arm64's lr, only written by the kernel's jump code before a .jr (see mark_written)
      if (!m_lr_written) {
        unsupported("read of the link register");
      }
      m_uses_jr = true;
      return "g2c_jr_ra";
    }
    if (reg == sr.off) {
      return "G2C_BASE_REG";  // the base of GOAL memory
    }
    if (reg == sr.st) {
      return "((g2c_gpr)" + symbol("#f") + ")";  // the symbol table: #f is at its start
    }
    // any other special register (arm64: exec-off, lr) has no C meaning
    if (emitter::reg_info(m_file->isa).get_info(reg).special) {
      unsupported("constraint to special register " +
                  emitter::reg_info(m_file->isa).get_info(reg).name);
    }
  }
  auto id = rv->ireg().id;
  if (rv->forced_on_stack()) {
    // (& var): in goalc it always lives in a stack slot and is read and written there. In C it's
    // a local whose address escapes (see finish), so the compiler keeps it in memory and reads
    // it again after any write through a pointer or any call.
    m_addr_taken.insert(id);
  }
  auto t = ctype(rv);
  auto it = m_vars.find(id);
  if (it == m_vars.end()) {
    m_vars[id] = t;
  } else {
    ASSERT(it->second == t);
  }
  return var_prefix(t) + std::to_string(id);
}

std::string CFunctionWriter::var_prefix(const std::string& ctype) {
  if (ctype == "float") {
    return "f";
  }
  if (ctype == "g2c_q") {
    return "q";
  }
  return "r";
}

bool CFunctionWriter::is_q(const RegVal* rv) const {
  auto c = rv->ireg().reg_class;
  return c == RegClass::VECTOR_FLOAT || c == RegClass::INT_128;
}

std::string CFunctionWriter::label(int ir_idx) {
  m_label_targets.insert(ir_idx);
  return "L" + std::to_string(ir_idx);
}

std::string CFunctionWriter::symbol(const std::string& name) {
  if (!m_file->in_debug_segment) {
    m_file->loaded_symbols.insert(name);
  }
  auto it = m_file->symbols.find(name);
  int idx;
  if (it == m_file->symbols.end()) {
    idx = (int)m_file->symbols.size();
    m_file->symbols[name] = idx;
  } else {
    idx = it->second;
  }
  return fmt::format("g2c_sym[{}] /* {} */", idx, escape_c_comment(name));
}

std::string CFunctionWriter::symbol_value_addr(const std::string& name) {
  auto sym = symbol(name);
  if (m_file->sym_value_offset == 0) {
    return sym;
  }
  return fmt::format("({} + ({}))", sym, m_file->sym_value_offset);
}

std::string CFunctionWriter::static_addr(const StaticObject* obj) {
  auto it = m_file->static_idx.find(obj);
  if (it == m_file->static_idx.end()) {
    unsupported("static object that doesn't belong to the file");
  }
  m_file->used_statics.insert(it->second);
  // the runtime gives the object's start; goalc points at start + get_addr_offset()
  // (e.g. +4 for a basic, after its type tag)
  auto off = obj->get_addr_offset();
  return fmt::format("(g2c_gpr)(g2c_static[{}] + {}u) /* {} */", it->second, off,
                     escape_c_comment(obj->print()));
}

std::string CFunctionWriter::function_addr(const FunctionEnv* fe) {
  auto it = m_file->func_addr_idx.find(fe);
  int idx;
  if (it == m_file->func_addr_idx.end()) {
    idx = (int)m_file->func_addr_idx.size();
    m_file->func_addr_idx[fe] = idx;
  } else {
    idx = it->second;
  }
  // like a static: the runtime gives its address in the loaded object (on the Vita the loader
  // puts the native C pointer there; in mixed mode it's goalc's code, patched if translated)
  return fmt::format("(g2c_gpr)g2c_fn[{}]", idx);
}

void CFunctionWriter::mark_written(const RegVal* rv) {
  std::optional<emitter::Register> constraint = rv->rlet_constraint();
  if (!constraint.has_value()) {
    auto it = m_everywhere.find(rv->ireg().id);
    if (it != m_everywhere.end()) {
      constraint = it->second->desired_register;
    }
  }
  if (!constraint.has_value()) {
    return;
  }
  if (*constraint == special_regs(m_file->isa).sp) {
    m_sp_written = true;
    m_uses_jr = true;
  } else if (emitter::reg_info(m_file->isa).get_info(*constraint).name == "x30") {
    m_lr_written = true;
    m_uses_jr = true;
  }
}

std::string CFunctionWriter::jr_arg(int i) {
  auto reg = emitter::reg_info(m_file->isa).get_gpr_arg_reg(i);
  for (auto& [id, c] : m_everywhere) {
    if (c->desired_register == reg && c->ireg.reg_class == RegClass::GPR_64) {
      auto it = m_vars.find(id);
      if (it != m_vars.end()) {
        return var_prefix(it->second) + std::to_string(id);
      }
    }
  }
  return "0";
}

bool CFunctionWriter::writes_pp() const {
  for (auto& [ir, text] : m_body) {
    (void)ir;
    if (text.rfind("G2C_PP = ", 0) == 0) {
      return true;
    }
  }
  return false;
}

bool CFunctionWriter::has_q_signature() const {
  if (ret_is_q) {
    return true;
  }
  for (bool q : param_is_q) {
    if (q) {
      return true;
    }
  }
  return false;
}

std::string CFunctionWriter::stack_addr(int slot) {
  m_uses_stack = true;
  // goalc: sp + 8 * slot - off. Here the stack area is a local array aligned to 16 (like
  // goalc's stack), and its GOAL address is its real address minus the base.
  return fmt::format("(g2c_gpr)((uintptr_t)(g2c_stk + {}) - (uintptr_t)g2c_mem)", slot * 8);
}

void CFunctionWriter::line(const std::string& text) {
  m_body.emplace_back(current_ir, text);
}

void CFunctionWriter::begin_ir(int ir_idx) {
  current_ir = ir_idx;
  m_body.emplace_back(ir_idx, std::string());
}

void CFunctionWriter::reg_set(const RegVal* dest, const RegVal* src) {
  auto d = var(dest);
  auto s = var(src);
  if (d == s) {
    return;  // a move to itself (clang's -Wself-assign rejects it in C)
  }
  if (is_gpr(dest) && is_gpr(src)) {
    line(fmt::format("{} = {};", d, s));
  } else if (is_float(dest) && is_float(src)) {
    line(fmt::format("{} = {};", d, s));
  } else if (is_float(dest) && is_gpr(src)) {
    // movd xmm, r32: takes the low 32 bits
    line(fmt::format("{} = g2c_bits_to_f((uint32_t){});", d, s));
  } else if (is_gpr(dest) && is_float(src)) {
    // movd r32, xmm + movsx: goalc sign-extends (like mfc1 on the PS2)
    line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)(int32_t)g2c_f_to_bits({});", d, s));
  } else if (is_q(dest) && is_q(src)) {
    line(fmt::format("{} = {};", d, s));
  } else if (is_float(dest) && is_q(src)) {
    // movss reg, reg: element 0
    line(fmt::format("{} = {}.f[0];", d, s));
  } else if (is_q(dest) && is_float(src)) {
    // movss reg, reg: only element 0, the rest of dest is kept
    line(fmt::format("{} = g2c_q_set_f0({}, {});", d, d, s));
  } else if (is_q(dest) && is_gpr(src)) {
    // movq xmm, r64: the low 64 bits, the upper half zeroed
    line(fmt::format("{} = g2c_q_from_gpr({});", d, s));
  } else if (is_gpr(dest) && is_q(src)) {
    // movq r64, xmm: the low 64 bits
    line(fmt::format("{} = (g2c_gpr){}.d[0];", d, s));
  } else {
    unsupported("reg_set between unsupported classes");
  }
}

std::string CFunctionWriter::finish(const std::string& c_name) {
  // Signature: 128-bit parameters and return (xmm1..xmm8 and xmm0 in goalc x86, v1..v8 and v0
  // on arm64) are g2c_q by value; the rest are g2c_gpr. A float parameter travels in a GPR (as
  // in GOAL), so a FLOAT register as a parameter shouldn't appear.
  param_is_q.clear();
  for (auto* p : params) {
    if (is_q(p)) {
      param_is_q.push_back(true);
    } else if (is_gpr(p)) {
      param_is_q.push_back(false);
    } else {
      unsupported("parameter that is neither a GPR nor 128 bits");
    }
  }
  ret_is_q = return_reg && is_q(return_reg);
  if (return_reg && !ret_is_q && !is_gpr(return_reg)) {
    unsupported("return that is neither a GPR nor 128 bits");
  }
  std::string out;
  // static: each file only exports its function table and its link function
  out += fmt::format("static {} {}(", ret_is_q ? "g2c_q" : "g2c_gpr", c_name);
  for (size_t i = 0; i < params.size(); i++) {
    out += fmt::format("{}{} a{}", i ? ", " : "", param_is_q[i] ? "g2c_q" : "g2c_gpr", i);
  }
  if (params.empty()) {
    out += "void";
  }
  out += ") {\n";

  if (m_uses_stack) {
    int bytes = std::max(16, m_env->stack_slots_used_for_stack_vars() * 8);
    out += fmt::format("  uint8_t g2c_stk[{}] __attribute__((aligned(16)));\n", bytes);
    // The C only uses g2c_stk's address as an integer; without this the compiler may not give
    // it real room in the frame, and calls overwrite it. The empty asm makes the address
    // escape: the array exists for the whole function and any call may touch it.
    out += "  __asm__ volatile(\"\" : : \"r\"(g2c_stk) : \"memory\");\n";
  }
  if (m_uses_jr) {
    out += "  g2c_gpr g2c_jr_sp = 0, g2c_jr_ra = 0;\n";
  }
  // declarations (all at the start: a goto can't jump over an initialization)
  for (auto& [id, t] : m_vars) {
    out += fmt::format("  {} {}{} = {};\n", t, var_prefix(t), id, t == "g2c_q" ? "{{0}}" : "0");
  }
  for (int id : m_addr_taken) {
    // the address escapes: it lives in memory for the whole function (see var())
    out += fmt::format("  __asm__ volatile(\"\" : : \"r\"(&{}{}) : \"memory\");\n",
                       var_prefix(m_vars.at(id)), id);
  }
  for (size_t i = 0; i < params.size(); i++) {
    out += fmt::format("  {} = a{};\n", var(params[i]), i);
  }

  int last_ir = -1;
  for (auto& [ir_idx, text] : m_body) {
    if (ir_idx != last_ir) {
      // start of an instruction: a label (if it's a target) and the IR as a comment
      if (m_label_targets.count(ir_idx)) {
        out += fmt::format("L{}:;\n", ir_idx);
      }
      out += fmt::format("  /* {} */\n", escape_c_comment(m_env->code().at(ir_idx)->print()));
      last_ir = ir_idx;
    }
    if (!text.empty()) {
      out += "  " + text + "\n";
    }
  }
  // target = the end of the function (index == number of instructions)
  int end_idx = (int)m_env->code().size();
  for (int target : m_label_targets) {
    if (target > end_idx) {
      unsupported(fmt::format("label outside the function ({})", target));
    }
  }
  if (m_label_targets.count(end_idx)) {
    out += fmt::format("L{}:;\n", end_idx);
  }
  if (return_reg) {
    out += fmt::format("  return {};\n", var(return_reg));
  } else {
    out += "  return g2c_x0;\n";
  }
  out += "}\n";
  if (!return_reg) {
    // g2c_x0 (see track_return_reg): GOAL's first argument register at entry
    std::string init = "0";
    if (!params.empty() && !param_is_q[0]) {
      init = "a0";
    }
    auto body = out.find(") {\n");
    out.insert(body + 4, fmt::format("  g2c_gpr g2c_x0 = {};\n", init));
  }
  return out;
}

void CFunctionWriter::track_return_reg(int ireg_id) {
  auto it = m_vars.find(ireg_id);
  if (it != m_vars.end() && it->second == "g2c_gpr" && !m_addr_taken.count(ireg_id)) {
    line(fmt::format("g2c_x0 = {}{};", var_prefix(it->second), ireg_id));
  }
}

std::vector<int> return_reg_writes(FunctionEnv* fe, int ir_idx, emitter::InstructionSet isa) {
  std::vector<int> out;
  const auto& alloc = fe->alloc_result();
  const auto ret = emitter::reg_info(isa).get_gpr_ret_reg();
  for (auto& w : fe->code().at(ir_idx)->to_rai().write) {
    if (w.reg_class != RegClass::GPR_64 || w.id < 0 || w.id >= (int)alloc.ass_as_ranges.size()) {
      continue;
    }
    auto& range = alloc.ass_as_ranges.at(w.id);
    if (range.has_info_at(ir_idx)) {
      auto& a = range.get(ir_idx);
      if (a.kind == Assignment::Kind::REGISTER && a.reg == ret) {
        out.push_back(w.id);
      }
    }
  }
  return out;
}

bool has_return_value(const FunctionEnv* fe) {
  for (auto& ir : fe->code()) {
    if (dynamic_cast<const IR_Return*>(ir.get())) {
      return true;
    }
  }
  return false;
}

///////////////////////////
// whole file
///////////////////////////

std::string function_goal_name(FunctionEnv* fe) {
  if (fe->method_of_type_name != "#f" && fe->method_id.has_value()) {
    return fmt::format("(method {} {})", *fe->method_id, fe->method_of_type_name);
  }
  // deftype creates the inspect method with this name and installs it as GOAL_INSPECT_METHOD
  const std::string auto_inspect = "autogenerated-inspect-method-of-";
  if (fe->name().rfind(auto_inspect, 0) == 0) {
    return fmt::format("(method {} {})", GOAL_INSPECT_METHOD,
                       fe->name().substr(auto_inspect.size()));
  }
  return fe->name();
}

namespace {

struct TranslatedFunction {
  std::string text;
  int nargs = 0;
  std::vector<bool> param_is_q;
  bool ret_is_q = false;
  bool has_q = false;
  bool writes_pp = false;
  bool kernel_jump = false;
};

TranslatedFunction translate_function(FunctionEnv* fe,
                                      const std::string& c_name,
                                      CFunctionWriter::FileState* file) {
  if (fe->is_asm_func) {
    unsupported("asm-func");
  }
  CFunctionWriter w(fe, file);
  w.check_constraints();
  w.tracks_return_reg = !has_return_value(fe);
  auto& code = fe->code();
  for (size_t i = 0; i < code.size(); i++) {
    w.begin_ir((int)i);
    code[i]->do_codegen_c(w);
    if (w.tracks_return_reg) {
      for (int id : return_reg_writes(fe, (int)i, file->isa)) {
        w.track_return_reg(id);
      }
    }
  }
  TranslatedFunction r;
  r.text = w.finish(c_name);
  r.nargs = (int)w.params.size();
  r.param_is_q = w.param_is_q;
  r.ret_is_q = w.ret_is_q;
  r.has_q = w.has_q_signature();
  r.writes_pp = w.writes_pp();
  r.kernel_jump = w.kernel_jump;
  return r;
}

/*!
 * A wrapper with one signature for the functions with 128-bit arguments or return, for desktop
 * mixed mode (GOAL -> C): takes GOAL's 8 GPR and 8 vector arguments in arrays and leaves the
 * 128-bit return in *qr. Not used on the Vita (the call is direct).
 */
std::string q_wrapper(const std::string& c_name, const TranslatedFunction& tf) {
  std::string call = c_name + "(";
  int gi = 0, qi = 0;
  for (size_t i = 0; i < tf.param_is_q.size(); i++) {
    call += i ? ", " : "";
    call += tf.param_is_q[i] ? fmt::format("q[{}]", qi++) : fmt::format("(g2c_gpr)g[{}]", gi++);
  }
  call += ")";
  std::string out = fmt::format(
      "static g2c_gpr {}__q(const uint64_t* g, const g2c_q* q, g2c_q* qr) {{\n"
      "  (void)g;\n  (void)q;\n  (void)qr;\n",
      c_name);
  if (tf.ret_is_q) {
    out += fmt::format("  *qr = {};\n  return 0;\n}}\n\n", call);
  } else {
    out += fmt::format("  return {};\n}}\n\n", call);
  }
  return out;
}

}  // namespace

FileResult emit_file(FileEnv* env,
                     const std::string& obj_name,
                     const StaticLocations& statics,
                     const FunctionLocations& func_locs,
                     const std::vector<u8>& object_data,
                     emitter::InstructionSet isa,
                     int sym_value_offset) {
  FileResult result;
  CFunctionWriter::FileState state;
  state.isa = isa;
  state.sym_value_offset = sym_value_offset;
  for (size_t i = 0; i < env->statics().size(); i++) {
    state.static_idx[env->statics()[i].get()] = (int)i;
  }
  std::string functions;
  struct TableEntry {
    std::string goal_name, c_name;
    int nargs;
    bool has_q;
    bool writes_pp;
    bool kernel_jump;
    FunctionLocation loc;
    // only in the all-native runtime (the Vita): the top level, and untranslated functions (fn 0,
    // so the runtime can put its own there, as for the kernel's asm functions)
    bool native_only = false;
    bool top_level = false;
    bool untranslated = false;
  };
  std::vector<TableEntry> table;
  std::set<std::string> used_c_names;

  const FunctionEnv* top = &env->top_level_function();
  for (auto& fe_ptr : env->functions()) {
    FunctionEnv* fe = fe_ptr.get();
    // The top level runs in goalc's code in desktop mixed mode (functions are replaced after it
    // runs); the all-native runtime runs its C, flagged G2C_FN_TOP_LEVEL.
    const bool is_top = fe == top;
    auto goal_name = is_top ? std::string("(top-level)") : function_goal_name(fe);
    auto c_name = mangle(goal_name);
    while (used_c_names.count(c_name)) {
      c_name += "_";
    }
    used_c_names.insert(c_name);

    auto state_backup = state;
    auto floc = func_locs.find(fe);
    state.in_debug_segment = floc != func_locs.end() && floc->second.seg == DEBUG_SEGMENT;
    try {
      auto tf = translate_function(fe, c_name, &state);
      int nargs = tf.nargs;
      const bool native_only = is_top;
      functions += fmt::format("/* {} */\n", escape_c_comment(goal_name));
      if (native_only) {
        functions += "#ifndef G2C_PC_MIXED\n";
      }
      functions += tf.text + "\n";
      if (tf.has_q) {
        functions += q_wrapper(c_name, tf);
      } else if (nargs > 6) {
        // jak-vita's x86 trampoline passes 6 arguments directly; with more, the desktop
        // runtime passes GOAL's 8 registers in an array
        functions += fmt::format("static g2c_gpr {}__arr(const uint64_t* a) {{\n  return {}(",
                                 c_name, c_name);
        for (int i = 0; i < nargs; i++) {
          functions += fmt::format("{}(g2c_gpr)a[{}]", i ? ", " : "", i);
        }
        functions += ");\n}\n\n";
      }
      if (native_only) {
        functions += "#endif\n\n";
      }
      FunctionLocation loc;
      auto lit = func_locs.find(fe);
      if (lit != func_locs.end()) {
        loc = lit->second;
      }
      TableEntry e{goal_name, c_name, nargs, tf.has_q, tf.writes_pp, tf.kernel_jump, loc};
      e.native_only = native_only;
      e.top_level = is_top;
      table.push_back(e);
      if (!is_top) {
        result.translated.push_back(goal_name);
      }
    } catch (Unsupported& e) {
      state = state_backup;
      if (!is_top) {
        result.skipped.push_back(fmt::format("{}: {}", goal_name, e.what()));
      } else {
        result.top_level_skipped = e.what();
      }
      functions += fmt::format("/* NOT TRANSLATED: {} -- {} */\n\n", escape_c_comment(goal_name),
                               escape_c_comment(e.what()));
      // the all-native runtime still gets its name and place (fn 0)
      FunctionLocation loc;
      auto lit = func_locs.find(fe);
      if (lit != func_locs.end()) {
        loc = lit->second;
      }
      TableEntry entry{goal_name, c_name, 0, false, false, false, loc};
      entry.native_only = true;
      entry.top_level = is_top;
      entry.untranslated = true;
      table.push_back(entry);
    }
  }

  // segment sizes of the generated object. v3 header (generate_header_v3): "GOAL",
  // u16 major, u16 minor, u32 version, u32 segment count, link_seg[3]{offset,size} and
  // code_seg[3]{offset,size}: segment seg's size is at 40 + 8 * seg + 4.
  u32 seg_sizes[3] = {0, 0, 0};
  if (object_data.size() >= 64 && memcmp(object_data.data(), "GOAL", 4) == 0) {
    for (int seg = 0; seg < 3; seg++) {
      memcpy(&seg_sizes[seg], object_data.data() + 40 + 8 * seg + 4, 4);
    }
  } else {
    throw std::runtime_error("goal2c: generated object without a v3 header");
  }

  auto file_c = mangle(obj_name);
  std::string out;
  out += fmt::format("/* Generated by goal2c from {}. Do not edit. */\n", obj_name);
  out += "#include \"goal2c_rt.h\"\n\n";
  // goalc's IR leaves registers that are written and never read: not an error here
  out += "#pragma GCC diagnostic ignored \"-Wunused-but-set-variable\"\n";
  out += "#pragma GCC diagnostic ignored \"-Wunused-variable\"\n\n";
  // symbol table: name -> GOAL address, filled in when linking
  std::vector<std::string> sym_names(state.symbols.size());
  for (auto& [name, idx] : state.symbols) {
    sym_names.at(idx) = name;
  }
  out += fmt::format("static uint32_t g2c_sym[{}];\n", std::max<size_t>(1, sym_names.size()));
  // statics: index = position in FileEnv::statics()
  out +=
      fmt::format("static uint32_t g2c_static[{}];\n", std::max<size_t>(1, env->statics().size()));
  // the file's function objects whose address is used (lambdas): index -> GOAL address
  out +=
      fmt::format("static uint32_t g2c_fn[{}];\n", std::max<size_t>(1, state.func_addr_idx.size()));
  out += fmt::format("void {}_link(void) {{\n", file_c);
  for (size_t i = 0; i < sym_names.size(); i++) {
    out += fmt::format(
        "  g2c_sym[{}] = {}(\"{}\");\n", i,
        state.loaded_symbols.count(sym_names[i]) ? "g2c_rt_symbol" : "G2C_RT_SYMBOL_DEBUG",
        sym_names[i]);
  }
  for (int i : state.used_statics) {
    auto* obj = env->statics().at(i).get();
    auto it = statics.find(obj);
    if (it == statics.end() || it->second.second < 0) {
      throw std::runtime_error(
          fmt::format("goal2c: unknown location of static {} of {}", i, obj_name));
    }
    out += fmt::format("  g2c_static[{}] = g2c_rt_static(\"{}\", {}, {});\n", i, obj_name,
                       it->second.first, it->second.second);
  }
  // in index order: the map is keyed by pointer, whose order changes from run to run
  std::vector<std::pair<int, const FunctionEnv*>> fn_addrs;
  for (auto& [f, i] : state.func_addr_idx) {
    fn_addrs.emplace_back(i, f);
  }
  std::sort(fn_addrs.begin(), fn_addrs.end());
  for (auto& [idx, fe] : fn_addrs) {
    auto it = func_locs.find(fe);
    if (it == func_locs.end() || it->second.offset < 0) {
      throw std::runtime_error(
          fmt::format("goal2c: unknown location of function {} of {}", fe->name(), obj_name));
    }
    out += fmt::format("  g2c_fn[{}] = g2c_rt_static(\"{}\", {}, {}); /* {} */\n", idx, obj_name,
                       it->second.seg, it->second.offset, escape_c_comment(fe->name()));
  }
  out += "}\n\n";
  out += functions;
  out += fmt::format("const g2c_func_entry {}_funcs[] = {{\n", file_c);
  for (auto& e : table) {
    // {name, fn, nargs, fn_arr, fn_q, flags, seg, offset, length}
    std::string flags;
    for (auto [on, name] :
         {std::pair{e.writes_pp, "G2C_FN_WRITES_PP"}, std::pair{e.top_level, "G2C_FN_TOP_LEVEL"},
          std::pair{e.untranslated, "G2C_FN_UNTRANSLATED"},
          std::pair{e.kernel_jump, "G2C_FN_KERNEL_JUMP"}}) {
      if (on) {
        flags += (flags.empty() ? "" : " | ") + std::string(name);
      }
    }
    if (flags.empty()) {
      flags = "0";
    }
    if (e.native_only) {
      out += "#ifndef G2C_PC_MIXED\n";
    }
    if (e.untranslated) {
      out += fmt::format("  {{\"{}\", 0, 0, 0, 0, {}, {}, {}, {}, 0, 0}},\n", e.goal_name, flags,
                         e.loc.seg, e.loc.offset, e.loc.length);
    } else {
      out += fmt::format(
          "  {{\"{}\", (void*){}, {}, {}, {}, {}, {}, {}, {}, 0, 0}},\n", e.goal_name, e.c_name,
          e.nargs, (!e.has_q && e.nargs > 6) ? "(void*)" + e.c_name + "__arr" : std::string("0"),
          e.has_q ? "(void*)" + e.c_name + "__q" : std::string("0"), flags, e.loc.seg, e.loc.offset,
          e.loc.length);
    }
    if (e.native_only) {
      out += "#endif\n";
    }
  }
  // (no typed entries: the typed convention is only in the LLVM IR)
  out += "  {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}\n};\n\n";
  out +=
      fmt::format("const g2c_file_info {}_info = {{\"{}\", {}_link, {}_funcs, {{{}, {}, {}}}}};\n",
                  file_c, obj_name, file_c, file_c, seg_sizes[0], seg_sizes[1], seg_sizes[2]);
  result.c_source = out;
  return result;
}

}  // namespace goal2c

///////////////////////////
// IR -> C
///////////////////////////
using goal2c::CFunctionWriter;
using goal2c::unsupported;

void IR::do_codegen_c(CFunctionWriter& w) {
  (void)w;
  unsupported("unsupported IR instruction: " + print());
}

void IR_ValueReset::do_codegen_c(CFunctionWriter& w) {
  // At the first instruction it marks the parameters (in order). After that it emits nothing.
  if (w.current_ir == 0) {
    for (auto* rv : m_args) {
      // a behavior's self is in the list but isn't an argument: it comes in pp
      if (w.is_pp(rv)) {
        continue;
      }
      w.params.push_back(rv);
    }
  }
}

void IR_Null::do_codegen_c(CFunctionWriter& w) {
  (void)w;
}

void IR_Nop::do_codegen_c(CFunctionWriter& w) {
  (void)w;
}

void IR_LoadConstant64::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("load-constant to a register that isn't a GPR");
  }
  w.line(fmt::format("{} = (g2c_gpr){};", w.var(m_dest), goal2c::hex64(m_value)));
}

void IR_LoadSymbolPointer::do_codegen_c(CFunctionWriter& w) {
  auto sym = w.symbol(m_name);
  if (w.is_gpr(m_dest)) {
    w.line(fmt::format("{} = {};", w.var(m_dest), sym));
  } else if (w.is_float(m_dest)) {
    // goalc x86 (#f only): movq xmm, s7 -> the low 32 bits as a float
    w.line(fmt::format("{} = g2c_bits_to_f((uint32_t){});", w.var(m_dest), sym));
  } else if (w.is_q(m_dest)) {
    w.line(fmt::format("{} = g2c_q_from_gpr({});", w.var(m_dest), sym));
  } else {
    unsupported("symbol pointer in a register of unknown class");
  }
}

void IR_GetSymbolValue::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("symbol value to a register that isn't a GPR");
  }
  auto sym = w.symbol_value_addr(m_src->name());
  if (m_sext) {
    w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)g2c_ld_s32({});", w.var(m_dest), sym));
  } else {
    w.line(fmt::format("{} = (g2c_gpr)g2c_ld_u32({});", w.var(m_dest), sym));
  }
}

void IR_SetSymbolValue::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_src)) {
    unsupported("set! of a symbol from a register that isn't a GPR");
  }
  w.line(fmt::format("g2c_st_u32({}, (uint32_t){});", w.symbol_value_addr(m_dest->name()),
                     w.var(m_src)));
}

void IR_RegSet::do_codegen_c(CFunctionWriter& w) {
  w.reg_set(m_dest, m_src);
}

void IR_Return::do_codegen_c(CFunctionWriter& w) {
  if (w.return_reg && w.return_reg->ireg().id != m_return_reg->ireg().id) {
    unsupported("several different return registers");
  }
  w.return_reg = m_return_reg;
  if (m_value->ireg().id != m_return_reg->ireg().id) {
    w.reg_set(m_return_reg, m_value);
  }
}

void IR_GotoLabel::do_codegen_c(CFunctionWriter& w) {
  ASSERT(m_resolved);
  w.line(fmt::format("goto {};", w.label(m_dest->idx)));
}

void IR_ConditionalBranch::do_codegen_c(CFunctionWriter& w) {
  ASSERT(m_resolved);
  auto a = w.var(condition.a);
  auto b = w.var(condition.b);
  std::string cond;
  if (condition.is_float) {
    if (condition.is_signed) {
      unsupported("signed float comparison (goalc doesn't generate it)");
    }
    const char* macro = nullptr;
    switch (condition.kind) {
      case ConditionKind::EQUAL:
        macro = "G2C_FEQ";
        break;
      case ConditionKind::NOT_EQUAL:
        macro = "G2C_FNE";
        break;
      case ConditionKind::LT:
        macro = "G2C_FLT";
        break;
      case ConditionKind::LEQ:
        macro = "G2C_FLE";
        break;
      case ConditionKind::GT:
        macro = "G2C_FGT";
        break;
      case ConditionKind::GEQ:
        macro = "G2C_FGE";
        break;
      default:
        unsupported("invalid condition");
    }
    cond = fmt::format("{}({}, {})", macro, a, b);
  } else {
    const char* op = nullptr;
    switch (condition.kind) {
      case ConditionKind::EQUAL:
        op = "==";
        break;
      case ConditionKind::NOT_EQUAL:
        op = "!=";
        break;
      case ConditionKind::LT:
        op = "<";
        break;
      case ConditionKind::LEQ:
        op = "<=";
        break;
      case ConditionKind::GT:
        op = ">";
        break;
      case ConditionKind::GEQ:
        op = ">=";
        break;
      default:
        unsupported("invalid condition");
    }
    if (condition.is_signed) {
      cond = fmt::format("(g2c_sgpr){} {} (g2c_sgpr){}", a, op, b);
    } else {
      cond = fmt::format("{} {} {}", a, op, b);
    }
  }
  w.line(fmt::format("if ({}) goto {};", cond, w.label(label.idx)));
}

void IR_IntegerMath::do_codegen_c(CFunctionWriter& w) {
  auto d = w.var(m_dest);
  auto arg = [&]() { return w.var(m_arg); };
  switch (m_kind) {
    case IntegerMathKind::ADD_64:
      w.line(fmt::format("{} = {} + {};", d, d, arg()));
      break;
    case IntegerMathKind::SUB_64:
      w.line(fmt::format("{} = {} - {};", d, d, arg()));
      break;
    case IntegerMathKind::AND_64:
      w.line(fmt::format("{} = {} & {};", d, d, arg()));
      break;
    case IntegerMathKind::OR_64:
      w.line(fmt::format("{} = {} | {};", d, d, arg()));
      break;
    case IntegerMathKind::XOR_64:
      w.line(fmt::format("{} = {} ^ {};", d, d, arg()));
      break;
    case IntegerMathKind::NOT_64:
      w.line(fmt::format("{} = ~{};", d, d));
      break;
    case IntegerMathKind::SHL_64:
      w.line(fmt::format("{} = {} << ({} & G2C_SHIFT_MASK);", d, d, (int)m_shift_amount));
      break;
    case IntegerMathKind::SHR_64:
      w.line(fmt::format("{} = {} >> ({} & G2C_SHIFT_MASK);", d, d, (int)m_shift_amount));
      break;
    case IntegerMathKind::SAR_64:
      w.line(fmt::format("{} = (g2c_gpr)((g2c_sgpr){} >> ({} & G2C_SHIFT_MASK));", d, d,
                         (int)m_shift_amount));
      break;
    // the shift count is masked to 6 bits, as goalc's backends do
    case IntegerMathKind::SHLV_64:
      w.line(fmt::format("{} = {} << ({} & G2C_SHIFT_MASK);", d, d, arg()));
      break;
    case IntegerMathKind::SHRV_64:
      w.line(fmt::format("{} = {} >> ({} & G2C_SHIFT_MASK);", d, d, arg()));
      break;
    case IntegerMathKind::SARV_64:
      w.line(fmt::format("{} = (g2c_gpr)((g2c_sgpr){} >> ({} & G2C_SHIFT_MASK));", d, d, arg()));
      break;
    case IntegerMathKind::IMUL_32:
      // 32-bit multiply; the PS2 sign-extends the result
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)(int32_t)((uint32_t){} * (uint32_t){});", d, d,
                         arg()));
      break;
    case IntegerMathKind::IMUL_64:
      w.line(fmt::format("{} = {} * {};", d, d, arg()));
      break;
    case IntegerMathKind::IDIV_32:
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)g2c_idiv32((int32_t){}, (int32_t){});", d, d,
                         arg()));
      break;
    case IntegerMathKind::IMOD_32:
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)g2c_imod32((int32_t){}, (int32_t){});", d, d,
                         arg()));
      break;
    // goalc sign-extends unsigned division too (like PCSX2)
    case IntegerMathKind::UDIV_32:
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)(int32_t)g2c_udiv32((uint32_t){}, (uint32_t){});",
                         d, d, arg()));
      break;
    case IntegerMathKind::UMOD_32:
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)(int32_t)g2c_umod32((uint32_t){}, (uint32_t){});",
                         d, d, arg()));
      break;
    default:
      unsupported("unknown integer operation");
  }
}

void IR_FloatMath::do_codegen_c(CFunctionWriter& w) {
  auto d = w.var(m_dest);
  auto a = w.var(m_arg);
  switch (m_kind) {
    case FloatMathKind::ADD_SS:
      w.line(fmt::format("{} = {} + {};", d, d, a));
      break;
    case FloatMathKind::SUB_SS:
      w.line(fmt::format("{} = {} - {};", d, d, a));
      break;
    case FloatMathKind::MUL_SS:
      w.line(fmt::format("{} = {} * {};", d, d, a));
      break;
    case FloatMathKind::DIV_SS:
      w.line(fmt::format("{} = {} / {};", d, d, a));
      break;
    // minss/maxss or fmin/fmax: see g2c_fmin in goal2c_rt.h
    case FloatMathKind::MIN_SS:
      w.line(fmt::format("{} = g2c_fmin({}, {});", d, d, a));
      break;
    case FloatMathKind::MAX_SS:
      w.line(fmt::format("{} = g2c_fmax({}, {});", d, d, a));
      break;
    case FloatMathKind::SQRT_SS:
      w.line(fmt::format("{} = __builtin_sqrtf({});", d, a));
      break;
    default:
      unsupported("unknown float operation");
  }
}

void IR_FloatToInt::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest) || !w.is_float(m_src)) {
    unsupported("float->int with unexpected classes");
  }
  w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)g2c_f2i({});", w.var(m_dest), w.var(m_src)));
}

void IR_IntToFloat::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_float(m_dest) || !w.is_gpr(m_src)) {
    unsupported("int->float with unexpected classes");
  }
  // cvtsi2ss from 32 bits
  w.line(fmt::format("{} = (float)(int32_t){};", w.var(m_dest), w.var(m_src)));
}

void IR_StaticVarLoad::do_codegen_c(CFunctionWriter& w) {
  if (w.is_q(m_dest)) {
    // goalc x86: loadvf_rip linked to the start of the static (16 bytes)
    w.line(fmt::format("{} = g2c_ld_q({});", w.var(m_dest), w.static_addr(m_src)));
    return;
  }
  auto* sf = dynamic_cast<const StaticFloat*>(m_src);
  if (!sf || !w.is_float(m_dest)) {
    unsupported("static load that isn't a float");
  }
  u32 bits;
  memcpy(&bits, &sf->value, 4);
  w.line(fmt::format("{} = g2c_bits_to_f(0x{:08x}u); /* {} */", w.var(m_dest), bits, sf->value));
}

void IR_LoadConstOffset::do_codegen_c(CFunctionWriter& w) {
  auto d = w.var(m_dest);
  auto addr = fmt::format("{} + {}", w.var(m_base), m_offset);
  if (w.is_gpr(m_dest)) {
    const char* fn = nullptr;
    switch (m_info.size) {
      case 1:
        fn = m_info.sign_extend ? "g2c_ld_s8" : "g2c_ld_u8";
        break;
      case 2:
        fn = m_info.sign_extend ? "g2c_ld_s16" : "g2c_ld_u16";
        break;
      case 4:
        fn = m_info.sign_extend ? "g2c_ld_s32" : "g2c_ld_u32";
        break;
      case 8:
        fn = "g2c_ld_u64";
        break;
      default:
        unsupported("load of unsupported size");
    }
    if (m_info.sign_extend) {
      w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr){}({});", d, fn, addr));
    } else {
      w.line(fmt::format("{} = (g2c_gpr){}({});", d, fn, addr));
    }
  } else if (w.is_float(m_dest) && m_info.size == 4 && !m_info.sign_extend &&
             m_info.reg == RegClass::FLOAT) {
    w.line(fmt::format("{} = g2c_ld_f32({});", d, addr));
  } else if (w.is_q(m_dest) && m_info.size == 16 && !m_info.sign_extend) {
    w.line(fmt::format("{} = g2c_ld_q({});", d, addr));
  } else {
    unsupported("load to an unsupported register");
  }
}

void IR_StoreConstOffset::do_codegen_c(CFunctionWriter& w) {
  auto v = w.var(m_value);
  auto addr = fmt::format("{} + {}", w.var(m_base), m_offset);
  if (w.is_gpr(m_value)) {
    switch (m_size) {
      case 1:
        w.line(fmt::format("g2c_st_u8({}, (uint8_t){});", addr, v));
        break;
      case 2:
        w.line(fmt::format("g2c_st_u16({}, (uint16_t){});", addr, v));
        break;
      case 4:
        w.line(fmt::format("g2c_st_u32({}, (uint32_t){});", addr, v));
        break;
      case 8:
        w.line(fmt::format("g2c_st_u64({}, (uint64_t){});", addr, v));
        break;
      default:
        unsupported("store of unsupported size");
    }
  } else if (w.is_float(m_value) && m_size == 4) {
    w.line(fmt::format("g2c_st_f32({}, {});", addr, v));
  } else if (w.is_q(m_value) && m_size == 16) {
    w.line(fmt::format("g2c_st_q({}, {});", addr, v));
  } else {
    unsupported("store from an unsupported register");
  }
}

void IR_StaticVarAddr::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("static address to a register that isn't a GPR");
  }
  w.line(fmt::format("{} = {};", w.var(m_dest), w.static_addr(m_src)));
}

void IR_FunctionCall::do_codegen_c(CFunctionWriter& w) {
  // goalc: add freg, off; call freg. goal2c uses G2C_CALLn (goal2c_rt.h): on the Vita it reads
  // the native C pointer of the function object (G2C_NATIVE_FN) and calls with the caller's
  // arity, as GOAL does (extra arguments are ignored; with AAPCS and SysV the caller cleans the
  // stack). In desktop mixed mode it goes through the runtime.
  if (!w.is_gpr(m_func)) {
    unsupported("call with the function in a register that isn't a GPR");
  }
  if (m_args.size() > 8) {
    unsupported("call with more than 8 arguments");
  }
  bool any_q = w.is_q(m_ret);
  for (auto* a : m_args) {
    if (w.is_q(a)) {
      any_q = true;
    } else if (!w.is_gpr(a)) {
      unsupported("call with an argument that is neither a GPR nor 128 bits");
    }
  }
  if (!any_q) {
    if (!w.is_gpr(m_ret)) {
      unsupported("call with a return that is neither a GPR nor 128 bits");
    }
    std::string args = w.var(m_func);
    for (auto* a : m_args) {
      args += ", " + w.var(a);
    }
    w.line(fmt::format("{} = G2C_CALL{}({});", w.var(m_ret), m_args.size(), args));
    return;
  }

  // With 128-bit arguments or return (goalc x86: xmm1..xmm8 in order among the 128-bit ones,
  // return in xmm0). On the Vita: a direct call with the exact signature of the C function
  // called (g2c_q by value). In mixed mode: the runtime loads the vector registers
  // (g2c_host_call_q).
  bool ret_q = w.is_q(m_ret);
  if (!ret_q && !w.is_gpr(m_ret)) {
    unsupported("call with a return that is neither a GPR nor 128 bits");
  }
  std::string sig, args, gprs, qs;
  for (size_t i = 0; i < m_args.size(); i++) {
    auto* a = m_args[i];
    bool q = w.is_q(a);
    sig += fmt::format("{}{}", i ? ", " : "", q ? "g2c_q" : "g2c_gpr");
    args += fmt::format("{}{}", i ? ", " : "", w.var(a));
    auto& list = q ? qs : gprs;
    list += fmt::format("{}{}", list.empty() ? "" : ", ", w.var(a));
  }
  if (sig.empty()) {
    sig = "void";
  }
  if (gprs.empty()) {
    gprs = "0";
  }
  // no 128-bit arguments: a null pointer (the runtime zeroes the vector registers)
  std::string qarr = qs.empty() ? "0" : fmt::format("(const g2c_q[8]){{{}}}", qs);
  auto ret = w.var(m_ret);
  w.line("#ifdef G2C_PC_MIXED");
  if (ret_q) {
    w.line(fmt::format(
        "{{ g2c_q g2c_qr; (void)g2c_host_call_q((uint32_t){}, (const uint64_t[8]){{{}}}, {}, "
        "&g2c_qr); {} = g2c_qr; }}",
        w.var(m_func), gprs, qarr, ret));
  } else {
    w.line(fmt::format(
        "{{ g2c_q g2c_qr; {} = (g2c_gpr)g2c_host_call_q((uint32_t){}, (const uint64_t[8]){{{}}}, "
        "{}, &g2c_qr); }}",
        ret, w.var(m_func), gprs, qarr));
  }
  w.line("#else");
  w.line(fmt::format("{} = (({}(*)({}))G2C_NATIVE_FN({}))({});", ret, ret_q ? "g2c_q" : "g2c_gpr",
                     sig, w.var(m_func), args));
  w.line("#endif");
}

void IR_FunctionAddr::do_codegen_c(CFunctionWriter& w) {
  // goalc x86: rip-relative lea of the function object (another function of the file) - r15
  if (!w.is_gpr(m_dest)) {
    unsupported("function address to a register that isn't a GPR");
  }
  w.line(fmt::format("{} = {};", w.var(m_dest), w.function_addr(m_src)));
}

void IR_RegValAddr::do_codegen_c(CFunctionWriter& w) {
  // goalc x86: lea dst, [rsp + the variable's slot]; sub dst, r15. Here the variable is a C
  // local with its address exposed (see CFunctionWriter::var).
  if (!w.is_gpr(m_dest)) {
    unsupported("variable address to a register that isn't a GPR");
  }
  auto src = w.var(m_src);
  w.line(fmt::format("{} = (g2c_gpr)((uintptr_t)&{} - (uintptr_t)g2c_mem);", w.var(m_dest), src));
}

///////////////////////////
// vectors and 128-bit integers (GOAL inline assembly: .add.vf, .pextlw, ...)
///////////////////////////

void IR_RegSetAsm::do_codegen_c(CFunctionWriter& w) {
  w.mark_written(m_dst);
  w.reg_set(m_dst, m_src);
}

void IR_AsmAdd::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dst) || !w.is_gpr(m_src)) {
    unsupported(".add on a register that isn't a GPR");
  }
  auto src = w.var(m_src);
  w.mark_written(m_dst);
  auto dst = w.var(m_dst);
  w.line(fmt::format("{} = {} + {};", dst, dst, src));
}

void IR_AsmSub::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dst) || !w.is_gpr(m_src)) {
    unsupported(".sub on a register that isn't a GPR");
  }
  auto src = w.var(m_src);
  w.mark_written(m_dst);
  auto dst = w.var(m_dst);
  w.line(fmt::format("{} = {} - {};", dst, dst, src));
}

void IR_JumpReg::do_codegen_c(CFunctionWriter& w) {
  // The kernel's non-local jumps: to return-from-thread (deactivate, abandon-thread), or to a new
  // state's code on a reset stack with lr = return-from-thread-dead (enter-state). The runtime
  // makes the jump; it doesn't return here.
  if (!w.is_gpr(m_src)) {
    unsupported(".jr to a register that isn't a GPR");
  }
  auto target = w.var(m_src);
  std::string args;
  for (int i = 0; i < 4; i++) {
    args += ", " + w.jr_arg(i);
  }
  w.kernel_jump = true;
  w.line(fmt::format("g2c_rt_jr((uint32_t){}, {}, {}{});", target, w.jr_sp(), w.jr_ra(), args));
  w.line("__builtin_unreachable();");
}

// (break): the exception GOAL raises for the debugger. goalc emits a breakpoint instruction; the
// C calls g2c_break (goal2c_rt.h), which does the same on the desktop. The all-native runtime
// (the Vita) logs it and carries on instead (g2c_rt_break).
void IR_AsmBreak::do_codegen_c(CFunctionWriter& w) {
  w.line("g2c_break();");
}

void IR_AsmFNop::do_codegen_c(CFunctionWriter& w) {
  (void)w;
}

void IR_AsmFWait::do_codegen_c(CFunctionWriter& w) {
  (void)w;
}

void IR_GetSymbolValueAsm::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("symbol value (asm) to a register that isn't a GPR");
  }
  auto sym = w.symbol_value_addr(m_sym_name);
  if (m_sext) {
    w.line(fmt::format("{} = (g2c_gpr)(g2c_sgpr)g2c_ld_s32({});", w.var(m_dest), sym));
  } else {
    w.line(fmt::format("{} = (g2c_gpr)g2c_ld_u32({});", w.var(m_dest), sym));
  }
}

namespace {
void need_q(CFunctionWriter& w, const RegVal* r, const char* what) {
  if (!w.is_q(r)) {
    unsupported(std::string(what) + ": operand that isn't 128 bits");
  }
}
}  // namespace

void IR_VFMath3Asm::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "vf3");
  need_q(w, m_src1, "vf3");
  need_q(w, m_src2, "vf3");
  const char* fn = nullptr;
  switch (m_kind) {
    case Kind::XOR:
      fn = "g2c_q_xor";
      break;
    case Kind::SUB:
      fn = "g2c_qf_sub";
      break;
    case Kind::ADD:
      fn = "g2c_qf_add";
      break;
    case Kind::MUL:
      fn = "g2c_qf_mul";
      break;
    case Kind::MAX:
      fn = "g2c_qf_max";
      break;
    case Kind::MIN:
      fn = "g2c_qf_min";
      break;
    case Kind::DIV:
      fn = "g2c_qf_div";
      break;
    default:
      unsupported("unknown vf operation");
  }
  w.line(fmt::format("{} = {}({}, {});", w.var(m_dst), fn, w.var(m_src1), w.var(m_src2)));
}

void IR_VFMath2Asm::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "vf2");
  need_q(w, m_src, "vf2");
  const char* fn = m_kind == Kind::ITOF ? "g2c_qf_itof" : "g2c_qf_ftoi";
  w.line(fmt::format("{} = {}({});", w.var(m_dst), fn, w.var(m_src)));
}

void IR_BlendVF::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "blend");
  need_q(w, m_src1, "blend");
  need_q(w, m_src2, "blend");
  w.line(fmt::format("{} = g2c_q_blend({}, {}, 0x{:x}u);", w.var(m_dst), w.var(m_src1),
                     w.var(m_src2), (unsigned)m_mask));
}

void IR_SplatVF::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "splat");
  need_q(w, m_src, "splat");
  unsigned ctrl;
  switch (m_element) {
    case emitter::Register::VF_ELEMENT::X:
      ctrl = 0b00000000;
      break;
    case emitter::Register::VF_ELEMENT::Y:
      ctrl = 0b01010101;
      break;
    case emitter::Register::VF_ELEMENT::Z:
      ctrl = 0b10101010;
      break;
    case emitter::Register::VF_ELEMENT::W:
      ctrl = 0b11111111;
      break;
    default:
      unsupported("splat without an element");
  }
  w.line(fmt::format("{} = g2c_q_swizzle({}, 0x{:x}u);", w.var(m_dst), w.var(m_src), ctrl));
}

void IR_SwizzleVF::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "swizzle");
  need_q(w, m_src, "swizzle");
  w.line(fmt::format("{} = g2c_q_swizzle({}, 0x{:x}u);", w.var(m_dst), w.var(m_src),
                     (unsigned)m_controlBytes));
}

void IR_SqrtVF::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "sqrt");
  need_q(w, m_src, "sqrt");
  w.line(fmt::format("{} = g2c_qf_sqrt({});", w.var(m_dst), w.var(m_src)));
}

void IR_Int128Math3Asm::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "int128");
  need_q(w, m_src1, "int128");
  need_q(w, m_src2, "int128");
  const char* fn = nullptr;
  switch (m_kind) {
    case Kind::PEXTUB:
      fn = "g2c_pextub";
      break;
    case Kind::PEXTUH:
      fn = "g2c_pextuh";
      break;
    case Kind::PEXTUW:
      fn = "g2c_pextuw";
      break;
    case Kind::PEXTLB:
      fn = "g2c_pextlb";
      break;
    case Kind::PEXTLH:
      fn = "g2c_pextlh";
      break;
    case Kind::PEXTLW:
      fn = "g2c_pextlw";
      break;
    case Kind::PCPYUD:
      fn = "g2c_pcpyud";
      break;
    case Kind::PCPYLD:
      fn = "g2c_pcpyld";
      break;
    case Kind::PSUBW:
      fn = "g2c_psubw";
      break;
    case Kind::PCEQB:
      fn = "g2c_pceqb";
      break;
    case Kind::PCEQH:
      fn = "g2c_pceqh";
      break;
    case Kind::PCEQW:
      fn = "g2c_pceqw";
      break;
    case Kind::PCGTB:
      fn = "g2c_pcgtb";
      break;
    case Kind::PCGTH:
      fn = "g2c_pcgth";
      break;
    case Kind::PCGTW:
      fn = "g2c_pcgtw";
      break;
    case Kind::POR:
      fn = "g2c_q_or";
      break;
    case Kind::PXOR:
      fn = "g2c_q_xor";
      break;
    case Kind::PAND:
      fn = "g2c_q_and";
      break;
    case Kind::PACKUSWB:
      fn = "g2c_packuswb";
      break;
    case Kind::PADDB:
      fn = "g2c_paddb";
      break;
    default:
      unsupported("unknown int128 operation");
  }
  w.line(fmt::format("{} = {}({}, {});", w.var(m_dst), fn, w.var(m_src1), w.var(m_src2)));
}

void IR_Int128Math2Asm::do_codegen_c(CFunctionWriter& w) {
  need_q(w, m_dst, "int128");
  need_q(w, m_src, "int128");
  if (!m_imm.has_value()) {
    unsupported("int128 without an immediate");
  }
  const char* fn = nullptr;
  switch (m_kind) {
    case Kind::PW_SLL:
      fn = "g2c_pw_sll";
      break;
    case Kind::PW_SRL:
      fn = "g2c_pw_srl";
      break;
    case Kind::PH_SLL:
      fn = "g2c_ph_sll";
      break;
    case Kind::PH_SRL:
      fn = "g2c_ph_srl";
      break;
    case Kind::PW_SRA:
      fn = "g2c_pw_sra";
      break;
    case Kind::VPSRLDQ:
      fn = "g2c_psrldq";
      break;
    case Kind::VPSLLDQ:
      fn = "g2c_pslldq";
      break;
    case Kind::VPSHUFLW:
      fn = "g2c_pshuflw";
      break;
    case Kind::VPSHUFHW:
      fn = "g2c_pshufhw";
      break;
    default:
      unsupported("unknown int128 operation");
  }
  w.line(fmt::format("{} = {}({}, {}u);", w.var(m_dst), fn, w.var(m_src), (unsigned)*m_imm));
}

void IR_GetStackAddr::do_codegen_c(CFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("stack address to a register that isn't a GPR");
  }
  w.line(fmt::format("{} = {};", w.var(m_dest), w.stack_addr(m_slot)));
}
