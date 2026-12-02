/*!
 * @file LLVMBackend.cpp
 * goal2ll: goalc's IR -> textual LLVM IR. See LLVMBackend.h. Each instruction mirrors its C
 * translation in CBackend.cpp (goal2c, from jak-vita, ISC), which mirrors goalc's backends.
 */
#include "LLVMBackend.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "LLVMNarrow.h"

#include "common/link_types.h"
#include "common/type_system/TypeSystem.h"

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

constexpr const char* kQ = "<4 x float>";  // 128-bit arguments and returns
//! A typed call's place in the body, expanded in finish (LLFunctionWriter::expand_typed_call).
constexpr const char* kTypedCallMark = "@typed-call ";
constexpr const char* kI128 = "i128";

std::string one_line(const std::string& s) {
  // newlines as spaces, and other control bytes and bytes outside ASCII (Jak 2's strings have the
  // game's own encoding) as \xNN, so the file is valid UTF-8
  std::string out;
  for (unsigned char c : s) {
    if (c == '\n' || c == '\r') {
      out += ' ';
    } else if (c >= 0x80 || (c < 0x20 && c != '\t')) {
      out += fmt::format("\\x{:02x}", c);
    } else {
      out += (char)c;
    }
  }
  return out;
}

//! An LLVM string constant body: c"...\00".
std::string ll_cstring(const std::string& s) {
  std::string out = "c\"";
  for (unsigned char c : s) {
    if (c >= 32 && c < 127 && c != '"' && c != '\\') {
      out.push_back((char)c);
    } else {
      out += fmt::format("\\{:02X}", c);
    }
  }
  out += "\\00\"";
  return out;
}

int bits_of(const std::string& int_type) {
  if (int_type == "i1") {
    return 1;
  }
  ASSERT(int_type.size() > 1 && int_type[0] == 'i');
  return std::stoi(int_type.substr(1));
}

//! uintptr_t's maximum, as an i64: 0xffffffff on a 32-bit target, -1 on a 64-bit one.
constexpr const char* kUintptrMax = "ptrtoint (ptr inttoptr (i64 -1 to ptr) to i64)";

}  // namespace

namespace {
//! GOAL2C_DEBUG_WIDE: where a typed call's 'p' argument that isn't proven zero-extended comes
//! from, through register moves (each first instruction that isn't a move), on stderr.
void debug_wide_arg(const std::vector<std::string>& lines, const std::string& value) {
  std::map<std::string, std::string> defs;
  std::map<std::string, std::vector<std::string>> stores;
  for (auto& l : lines) {
    auto eq = l.find(" = ");
    if (!l.empty() && l[0] == '%' && eq != std::string::npos) {
      defs[l.substr(0, eq)] = l;
    } else if (l.rfind("store i64 ", 0) == 0 && l.find("zeroinitializer") == std::string::npos) {
      auto c = l.find(", ptr ");
      stores[l.substr(c + 6)].push_back(l.substr(10, c - 10));
    }
  }
  std::set<std::string> seen;
  std::vector<std::string> todo = {value};
  while (!todo.empty()) {
    auto v = todo.back();
    todo.pop_back();
    if (!seen.insert(v).second) {
      continue;
    }
    auto d = defs.find(v);
    if (d == defs.end()) {
      fprintf(stderr, "[wide-arg] leaf %s\n", v.c_str());
      continue;
    }
    auto p = d->second.find("load i64, ptr %v");
    if (p != std::string::npos) {
      for (auto& sv : stores[d->second.substr(p + 14)]) {
        todo.push_back(sv);
      }
      continue;
    }
    fprintf(stderr, "[wide-arg] leaf %s\n", d->second.c_str());
  }
}

bool pointer_like(const TypeSystem* ts, const TypeSpec& t) {
  try {
    return ts->tc(TypeSpec("structure"), t) || ts->tc(TypeSpec("pointer"), t) ||
           ts->tc(TypeSpec("inline-array"), t);
  } catch (std::exception&) {
    return false;
  }
}
}  // namespace

char typed_class(const TypeSystem* ts,
                 const TypeSpec& t_in,
                 bool is_return,
                 const std::string& method_type) {
  // GOAL2C_TYPED_CLASSES limits the classes used, to find which one a problem comes from: p
  // (pointer-like arguments), P (pointer-like returns), f (floats), n (none returns). Default
  // "pPf". n stays off: a none return as i32 drops the upper half of what the function leaves in
  // its return register, and some callers use it (with n, the Vita runtime's DMA broke before the
  // first level: DirectRenderer saw a GIF tag it doesn't support). A p argument stays 64-bit
  // where the callee's body reads its upper half or the caller's value isn't proven
  // zero-extended (LLFunctionWriter::finish): GOAL code passes handles through pointer
  // parameters. P returns are truncated as declared.
  static const std::string allowed = [] {
    const char* e = std::getenv("GOAL2C_TYPED_CLASSES");
    return std::string(e ? e : "pPf");
  }();
  auto use = [&](char c) { return allowed.find(c) != std::string::npos; };
  TypeSpec t = t_in;
  if (t.base_type() == "_type_" && method_type != "#f" && !method_type.empty()) {
    t = TypeSpec(method_type);
  }
  if (is_return && t.base_type() == "none") {
    return use('n') ? 'n' : 'w';
  }
  if (pointer_like(ts, t)) {
    return use(is_return ? 'P' : 'p') ? 'p' : 'w';
  }
  try {
    if (ts->tc(TypeSpec("float"), t)) {
      return use('f') ? 'f' : 'w';
    }
  } catch (std::exception&) {
  }
  return 'w';
}

std::string typed_signature(const TypeSystem* ts,
                            const TypeSpec& fn_type,
                            const std::string& method_type) {
  if (!ts || fn_type.base_type() != "function" || fn_type.arg_count() == 0) {
    return "";
  }
  std::string sig;
  for (size_t i = 0; i < fn_type.arg_count(); i++) {
    const auto& t = fn_type.get_arg(i);
    bool ret = i + 1 == fn_type.arg_count();
    if (t.base_type() == "_varargs_") {
      return "";
    }
    // (128-bit arguments and returns: the callers and callees skip the typed convention)
    if (ret) {
      sig.push_back(':');
    }
    sig.push_back(typed_class(ts, t, ret, method_type));
  }
  return sig;
}

bool typed_signature_useful(const std::string& sig) {
  for (char c : sig) {
    if (c != 'w' && c != ':') {
      return true;
    }
  }
  return false;
}

u32 typed_signature_code(const std::string& sig) {
  // FNV-1a, in 24 bits under a top byte of 0xff: never a GOAL address (the third word of a
  // function object the runtime didn't install can be the next object's type)
  u32 h = 2166136261u;
  for (char c : sig) {
    h ^= (u8)c;
    h *= 16777619u;
  }
  return 0xff000000u | (h & 0xffffffu);
}

namespace {
//! LLVM type of a typed class.
const char* typed_ll(char c) {
  return c == 'w' ? "i64" : "i32";
}
//! "pw:p" -> "pw_p", for adapter names.
std::string sig_name(const std::string& sig) {
  std::string s = sig;
  std::replace(s.begin(), s.end(), ':', '_');
  return s;
}
}  // namespace

///////////////////////////
// LLFunctionWriter
///////////////////////////

LLFunctionWriter::LLFunctionWriter(const FunctionEnv* env, FileState* file, const LLOptions& opt)
    : m_env(env), m_file(file), m_opt(opt) {
  for (auto& c : const_cast<FunctionEnv*>(env)->constraints()) {
    if (c.contrain_everywhere) {
      m_everywhere[c.ireg.id] = &c;
    }
  }
}

std::string LLFunctionWriter::gpr() const {
  return m_opt.gpr_bits == 32 ? "i32" : "i64";
}

bool LLFunctionWriter::is_gpr(const RegVal* rv) const {
  return rv->ireg().reg_class == RegClass::GPR_64;
}

bool LLFunctionWriter::is_float(const RegVal* rv) const {
  return rv->ireg().reg_class == RegClass::FLOAT;
}

bool LLFunctionWriter::is_q(const RegVal* rv) const {
  auto c = rv->ireg().reg_class;
  return c == RegClass::VECTOR_FLOAT || c == RegClass::INT_128;
}

bool LLFunctionWriter::sem_arm64() const {
  return m_file->isa == emitter::InstructionSet::ARM64;
}

std::string LLFunctionWriter::type(const RegVal* rv) const {
  switch (rv->ireg().reg_class) {
    case RegClass::GPR_64:
      return gpr();
    case RegClass::FLOAT:
      return "float";
    case RegClass::VECTOR_FLOAT:
      return kQ;
    case RegClass::INT_128:
      return kI128;
    default:
      unsupported("invalid register class");
  }
}

LLFunctionWriter::Special LLFunctionWriter::special(const RegVal* rv) const {
  std::optional<emitter::Register> constraint = rv->rlet_constraint();
  if (!constraint.has_value()) {
    auto it = m_everywhere.find(rv->ireg().id);
    if (it != m_everywhere.end()) {
      constraint = it->second->desired_register;
    }
  }
  if (!constraint.has_value()) {
    return Special::NONE;
  }
  const auto& info = emitter::reg_info(m_file->isa);
  auto reg = *constraint;
  Special s = Special::NONE;
  if (reg == info.get_process_reg()) {
    s = Special::PP;
  } else if (reg == info.get_stack_reg()) {
    s = Special::SP;
  } else if (reg == info.get_offset_reg()) {
    s = Special::OFF;
  } else if (reg == info.get_st_reg()) {
    s = Special::ST;
  } else if (reg == info.get_exec_base_reg()) {
    s = Special::EXEC;  // arm64's executable view: a function's address is its GOAL address
  } else if (info.get_info(reg).name == "x30") {
    s = Special::LR;  // arm64's lr: only written by the kernel's jump code (jump_reg)
  } else if (info.get_info(reg).special) {
    unsupported("constraint to special register " + info.get_info(reg).name);
  }
  if (s != Special::NONE && !is_gpr(rv)) {
    unsupported("special register in a register that isn't a GPR");
  }
  return s;
}

bool LLFunctionWriter::is_pp(const RegVal* rv) const {
  return special(rv) == Special::PP;
}

void LLFunctionWriter::check_constraints() const {
  const auto& info = emitter::reg_info(m_file->isa);
  for (auto& c : const_cast<FunctionEnv*>(m_env)->constraints()) {
    auto r = c.desired_register;
    bool sp = r == info.get_process_reg() || r == info.get_stack_reg() || r == info.get_st_reg() ||
              r == info.get_offset_reg() || r == info.get_exec_base_reg();
    if (sp && !c.contrain_everywhere) {
      unsupported("constraint to a special register (pp/sp/st/off) at one instruction");
    }
  }
}

std::string LLFunctionWriter::emit(const std::string& rhs) {
  auto name = fmt::format("%t{}", m_tmp++);
  m_body.emplace_back(current_ir, name + " = " + rhs);
  return name;
}

void LLFunctionWriter::line(const std::string& text) {
  m_body.emplace_back(current_ir, text);
}

void LLFunctionWriter::begin_ir(int ir_idx) {
  current_ir = ir_idx;
  m_body.emplace_back(ir_idx, std::string());
}

std::string LLFunctionWriter::entry_alloca(const std::string& name,
                                           const std::string& type,
                                           int align) {
  if (!m_entry_names.count(name)) {
    m_entry_names.insert(name);
    m_entry.push_back(fmt::format("{} = alloca {}, align {}", name, type, align));
  }
  return name;
}

std::string LLFunctionWriter::var(const RegVal* rv) {
  auto id = rv->ireg().id;
  auto t = type(rv);
  auto it = m_vars.find(id);
  if (it == m_vars.end()) {
    m_vars[id] = t;
  } else {
    ASSERT(it->second == t);
  }
  if (m_opt.narrow_types && m_opt.types && is_gpr(rv)) {
    // pointer-like: every RegVal of this register has a structure (basics, symbols...), pointer
    // or inline-array type
    const auto& ts = rv->type();
    bool p = false;
    try {
      // level 2: structures (basics, symbols, processes...); level 3: pointers too, which
      // GOAL code does arithmetic on
      p = m_opt.types->tc(TypeSpec("structure"), ts) ||
          (m_opt.narrow_types_pointers && (m_opt.types->tc(TypeSpec("pointer"), ts) ||
                                           m_opt.types->tc(TypeSpec("inline-array"), ts)));
    } catch (std::exception&) {
      p = false;
    }
    auto pit = m_var_ptr.find(id);
    m_var_ptr[id] = (pit == m_var_ptr.end() ? true : pit->second) && p;
  }
  return fmt::format("%v{}", id);
}

std::string LLFunctionWriter::to_gpr(const std::string& v, const std::string& from, bool sign) {
  int fb = bits_of(from), tb = m_opt.gpr_bits;
  if (fb == tb) {
    return v;
  }
  if (fb < tb) {
    return emit(fmt::format("{} {} {} to {}", sign ? "sext" : "zext", from, v, gpr()));
  }
  return emit(fmt::format("trunc {} {} to {}", from, v, gpr()));
}

std::string LLFunctionWriter::from_gpr(const std::string& v, const std::string& to) {
  int fb = m_opt.gpr_bits, tb = bits_of(to);
  if (fb == tb) {
    return v;
  }
  if (tb < fb) {
    return emit(fmt::format("trunc {} {} to {}", gpr(), v, to));
  }
  return emit(fmt::format("zext {} {} to {}", gpr(), v, to));
}

std::string LLFunctionWriter::qcast(const std::string& v,
                                    const std::string& from,
                                    const std::string& to) {
  if (from == to) {
    return v;
  }
  return emit(fmt::format("bitcast {} {} to {}", from, v, to));
}

std::string LLFunctionWriter::read(const RegVal* rv) {
  switch (special(rv)) {
    case Special::PP: {
      auto p = emit("load ptr, ptr @g2c_pp_ptr");
      auto v = emit(fmt::format("load i64, ptr {}", p));
      return to_gpr(v, "i64", false);
    }
    case Special::SP: {
      if (m_sp_written) {
        return emit(fmt::format("load {}, ptr %jr_sp", gpr()));
      }
      auto fa = emit("call ptr @llvm.frameaddress.p0(i32 0)");
      return to_gpr(emit(fmt::format("ptrtoint ptr {} to i64", fa)), "i64", false);
    }
    case Special::OFF:
      return to_gpr(emit("ptrtoint ptr %mem to i64"), "i64", false);
    case Special::ST:
      return to_gpr(symbol("#f"), "i32", false);
    case Special::EXEC:
      return gpr_const(0);
    case Special::LR:
      if (!m_lr_written) {
        unsupported("read of the link register");
      }
      return emit(fmt::format("load {}, ptr %jr_ra", gpr()));
    case Special::NONE:
      break;
  }
  auto t = type(rv);
  return emit(fmt::format("load {}, ptr {}", t, var(rv)));
}

void LLFunctionWriter::write(const RegVal* rv, const std::string& value) {
  switch (special(rv)) {
    case Special::PP: {
      m_writes_pp = true;
      auto p = emit("load ptr, ptr @g2c_pp_ptr");
      line(fmt::format("store i64 {}, ptr {}", from_gpr(value, "i64"), p));
      return;
    }
    case Special::SP:
      // only the kernel's jump code writes sp, right before a .jr (jump_reg). Zero at entry,
      // like the C's g2c_jr_sp: a .jr on another path than the write passes 0.
      if (!m_entry_names.count("%jr_sp")) {
        entry_alloca("%jr_sp", gpr(), 8);
        m_entry.push_back(fmt::format("store {} 0, ptr %jr_sp", gpr()));
      }
      m_sp_written = true;
      line(fmt::format("store {} {}, ptr %jr_sp", gpr(), value));
      return;
    case Special::LR:
      if (!m_entry_names.count("%jr_ra")) {
        entry_alloca("%jr_ra", gpr(), 8);
        m_entry.push_back(fmt::format("store {} 0, ptr %jr_ra", gpr()));
      }
      m_lr_written = true;
      line(fmt::format("store {} {}, ptr %jr_ra", gpr(), value));
      return;
    case Special::OFF:
    case Special::ST:
    case Special::EXEC:
      unsupported("write to a read-only special register (st/off/exec)");
    case Special::NONE:
      break;
  }
  line(fmt::format("store {} {}, ptr {}", type(rv), value, var(rv)));
}

void LLFunctionWriter::jump_reg(const RegVal* target) {
  if (!is_gpr(target)) {
    unsupported(".jr to a register that isn't a GPR");
  }
  auto t = from_gpr(read(target), "i32");
  auto sp = m_sp_written ? from_gpr(read_special_local("%jr_sp"), "i64") : std::string("0");
  auto ra = m_lr_written ? from_gpr(read_special_local("%jr_ra"), "i64") : std::string("0");
  std::string args;
  const auto& info = emitter::reg_info(m_file->isa);
  for (int i = 0; i < 4; i++) {
    std::string a = "0";
    auto reg = info.get_gpr_arg_reg(i);
    for (auto& [id, c] : m_everywhere) {
      auto it = m_vars.find(id);
      if (c->desired_register == reg && it != m_vars.end() && it->second == gpr()) {
        a = from_gpr(emit(fmt::format("load {}, ptr %v{}", gpr(), id)), "i64");
        break;
      }
    }
    args += ", i64 " + a;
  }
  m_kernel_jump = true;
  line(fmt::format("call void @g2c_rt_jr(i32 {}, i64 {}, i64 {}{})", t, sp, ra, args));
  line("unreachable");
  // what follows the .jr (keeping the argument registers live) is dead: a new block for it
  line(fmt::format("D{}:", m_blocks++));
}

std::string LLFunctionWriter::read_special_local(const std::string& name) {
  return emit(fmt::format("load {}, ptr {}", gpr(), name));
}

std::string LLFunctionWriter::read_q(const RegVal* rv, const std::string& as) {
  if (!is_q(rv)) {
    unsupported("operand that isn't 128-bit");
  }
  return qcast(read(rv), type(rv), as);
}

void LLFunctionWriter::write_q(const RegVal* rv, const std::string& v, const std::string& from) {
  if (!is_q(rv)) {
    unsupported("destination that isn't 128-bit");
  }
  write(rv, qcast(v, from, type(rv)));
}

std::string LLFunctionWriter::gpr_const(u64 v) const {
  if (m_opt.gpr_bits == 32) {
    return std::to_string((s32)(u32)v);
  }
  return std::to_string((s64)v);
}

std::string LLFunctionWriter::mem_ptr(const std::string& goal_addr) {
  // G2C_ADDR: base + address. On a 32-bit target the index is truncated, as uintptr_t is.
  return emit(fmt::format("getelementptr i8, ptr %mem, {} {}", gpr(), goal_addr));
}

std::string LLFunctionWriter::symbol(const std::string& name) {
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
  auto p = emit(fmt::format("getelementptr i32, ptr @g2c_sym, i32 {}", idx));
  return emit(fmt::format("load i32, ptr {} ; {}", p, one_line(name)));
}

std::string LLFunctionWriter::symbol_value_addr(const std::string& name) {
  auto sym = symbol(name);
  if (m_file->sym_value_offset == 0) {
    return sym;
  }
  return emit(fmt::format("add i32 {}, {}", sym, m_file->sym_value_offset));
}

std::string LLFunctionWriter::static_addr(const StaticObject* obj) {
  auto it = m_file->static_idx.find(obj);
  if (it == m_file->static_idx.end()) {
    unsupported("static object from another file");
  }
  m_file->used_statics.insert(it->second);
  auto p = emit(fmt::format("getelementptr i32, ptr @g2c_static, i32 {}", it->second));
  auto base = emit(fmt::format("load i32, ptr {}", p));
  // (g2c_gpr)(g2c_static[i] + off): a 32-bit sum
  auto a = emit(
      fmt::format("add i32 {}, {} ; {}", base, obj->get_addr_offset(), one_line(obj->print())));
  return to_gpr(a, "i32", false);
}

std::string LLFunctionWriter::function_addr(const FunctionEnv* fe) {
  auto it = m_file->func_addr_idx.find(fe);
  int idx;
  if (it == m_file->func_addr_idx.end()) {
    idx = (int)m_file->func_addr_idx.size();
    m_file->func_addr_idx[fe] = idx;
  } else {
    idx = it->second;
  }
  auto p = emit(fmt::format("getelementptr i32, ptr @g2c_fn, i32 {}", idx));
  return to_gpr(emit(fmt::format("load i32, ptr {}", p)), "i32", false);
}

std::string LLFunctionWriter::stack_addr(int slot) {
  m_stack_bytes = std::max(16, m_env->stack_slots_used_for_stack_vars() * 8);
  auto p = emit(fmt::format("getelementptr i8, ptr %g2c_stk, i32 {}", slot * 8));
  auto pi = emit(fmt::format("ptrtoint ptr {} to i64", p));
  auto mi = emit("ptrtoint ptr %mem to i64");
  auto d = emit(fmt::format("sub i64 {}, {}", pi, mi));
  // (uintptr_t)a - (uintptr_t)g2c_mem: wraps at the pointer width
  return to_gpr(emit(fmt::format("and i64 {}, {}", d, kUintptrMax)), "i64", false);
}

std::string LLFunctionWriter::var_addr(const RegVal* rv) {
  if (special(rv) != Special::NONE) {
    unsupported("address of a special register");
  }
  auto pi = emit(fmt::format("ptrtoint ptr {} to i64", var(rv)));
  auto mi = emit("ptrtoint ptr %mem to i64");
  auto d = emit(fmt::format("sub i64 {}, {}", pi, mi));
  return to_gpr(emit(fmt::format("and i64 {}, {}", d, kUintptrMax)), "i64", false);
}

std::string LLFunctionWriter::label(int ir_idx) {
  m_label_targets.insert(ir_idx);
  return fmt::format("%L{}", ir_idx);
}

void LLFunctionWriter::jump(const std::string& target) {
  line(fmt::format("br label {}", target));
  line(fmt::format("D{}:", m_blocks++));  // unreachable unless it's a label too
}

void LLFunctionWriter::branch(const std::string& cond, const std::string& target) {
  int n = m_blocks++;
  line(fmt::format("br i1 {}, label {}, label %N{}", cond, target, n));
  line(fmt::format("N{}:", n));
}

void LLFunctionWriter::call(const RegVal* ret,
                            const RegVal* f,
                            const std::vector<const RegVal*>& args) {
  if (!is_gpr(f)) {
    unsupported("call with the function in a register that isn't a GPR");
  }
  if (args.size() > 8) {
    unsupported("call with more than 8 arguments");
  }
  bool ret_q = is_q(ret);
  if (!ret_q && !is_gpr(ret)) {
    unsupported("call with a return that isn't a GPR or 128-bit");
  }
  bool any_q = ret_q;
  for (auto* a : args) {
    if (is_q(a)) {
      any_q = true;
    } else if (!is_gpr(a)) {
      unsupported("call with an argument that isn't a GPR or 128-bit");
    }
  }
  auto fv = read(f);
  std::vector<std::string> vals;
  for (auto* a : args) {
    vals.push_back(is_q(a) ? read_q(a, kQ) : read(a));
  }

  if (m_opt.mixed) {
    if (m_opt.gpr_bits != 64) {
      unsupported("mixed mode with 32-bit GPRs");
    }
    auto f32 = emit(fmt::format("trunc i64 {} to i32", fv));
    if (!any_q) {
      // g2c_host_call(fn, nargs, (const uint64_t[]){args})
      auto arr = entry_alloca("%callargs", "[8 x i64]", 8);
      for (size_t i = 0; i < vals.size(); i++) {
        auto p = emit(fmt::format("getelementptr i64, ptr {}, i32 {}", arr, i));
        line(fmt::format("store i64 {}, ptr {}", vals[i], p));
      }
      auto r = emit(
          fmt::format("call i64 @g2c_host_call(i32 {}, i32 {}, ptr {})", f32, args.size(), arr));
      write(ret, r);
      return;
    }
    // g2c_host_call_q(fn, g8, q8 or NULL, &qret): GPR and 128-bit arguments in order, the rest
    // zero (as the C's compound literals)
    auto g8 = entry_alloca("%callargs", "[8 x i64]", 8);
    auto q8 = entry_alloca("%callq", "[8 x <4 x float>]", 16);
    auto qr = entry_alloca("%callqr", kQ, 16);
    line(fmt::format("store [8 x i64] zeroinitializer, ptr {}", g8));
    bool has_q_arg = false;
    for (auto* a : args) {
      has_q_arg |= is_q(a);
    }
    if (has_q_arg) {
      line(fmt::format("store [8 x <4 x float>] zeroinitializer, ptr {}", q8));
    }
    int gi = 0, qi = 0;
    for (size_t i = 0; i < args.size(); i++) {
      if (is_q(args[i])) {
        auto p = emit(fmt::format("getelementptr <4 x float>, ptr {}, i32 {}", q8, qi++));
        line(fmt::format("store <4 x float> {}, ptr {}, align 16", vals[i], p));
      } else {
        auto p = emit(fmt::format("getelementptr i64, ptr {}, i32 {}", g8, gi++));
        line(fmt::format("store i64 {}, ptr {}", vals[i], p));
      }
    }
    auto r = emit(fmt::format("call i64 @g2c_host_call_q(i32 {}, ptr {}, ptr {}, ptr {})", f32, g8,
                              has_q_arg ? q8 : "null", qr));
    if (ret_q) {
      auto v = emit(fmt::format("load <4 x float>, ptr {}, align 16", qr));
      write_q(ret, v, kQ);
    } else {
      write(ret, r);
    }
    return;
  }

  // the typed convention (LLOptions::typed_calls): the callee's typed entry if its signature
  // is the one the caller's type gives, else an adapter to its 64-bit entry
  if (m_opt.typed_calls && m_opt.types && !any_q) {
    auto sig = typed_signature(m_opt.types, f->type());
    if (typed_signature_useful(sig) && sig.size() == args.size() + 2) {
      // the arguments' classes are decided in finish: a 'p' argument goes in 32 bits only where
      // its value is proven to be a zero-extended 32-bit one
      TypedCall tc;
      tc.sig = sig;
      tc.use = sig;
      tc.fv = fv;
      tc.vals = vals;
      tc.fo = mem_ptr(fv);
      // after the 64-bit entry's pointer: the typed entry's, then the code (+4 and +8 on the
      // Vita; +8 and +16 with 64-bit pointers, as in the desktop bench)
      auto sp = emit(fmt::format("getelementptr ptr, ptr {}, i32 2", tc.fo));
      tc.code = emit(fmt::format("load i32, ptr {}, align 4", sp));
      auto tpp = emit(fmt::format("getelementptr ptr, ptr {}, i32 1", tc.fo));
      tc.tp = emit(fmt::format("load ptr, ptr {}, align 4", tpp));
      int k = (int)m_typed_calls.size();
      m_typed_calls.push_back(tc);
      line(fmt::format("{}{}", kTypedCallMark, k));
      auto r = fmt::format("%d{}.r", k);
      write(ret, r);
      return;
    }
  }

  // native: the function object holds the C function's pointer where its code would be
  // (G2C_NATIVE_FN), called with the caller's arity and the arguments' types
  auto fp = emit(fmt::format("load ptr, ptr {}", mem_ptr(fv)));
  if (m_opt.native_check) {
    fp = emit(fmt::format("call ptr @g2c_native_fn(ptr {}, i32 {})", fp, from_gpr(fv, "i32")));
  }
  std::string arglist;
  for (size_t i = 0; i < vals.size(); i++) {
    arglist += fmt::format("{}{} {}", i ? ", " : "", is_q(args[i]) ? kQ : gpr(), vals[i]);
  }
  auto r = emit(fmt::format("call {} {}({})", ret_q ? kQ : gpr(), fp, arglist));
  if (ret_q) {
    write_q(ret, r, kQ);
  } else {
    write(ret, r);
  }
}

std::vector<std::string> LLFunctionWriter::expand_typed_call(int k) const {
  const auto& tc = m_typed_calls.at(k);
  const auto& use = tc.use;
  std::vector<std::string> out;
  auto d = [&](const std::string& n) { return fmt::format("%d{}.{}", k, n); };
  if (!typed_signature_useful(use)) {
    // every class 'w': the 64-bit entry, as an untyped call
    out.push_back(fmt::format("{} = load ptr, ptr {}", d("fp0"), tc.fo));
    std::string fp = d("fp0");
    if (m_opt.native_check) {
      out.push_back(fmt::format("{} = trunc i64 {} to i32", d("f"), tc.fv));
      out.push_back(
          fmt::format("{} = call ptr @g2c_native_fn(ptr {}, i32 {})", d("fp"), fp, d("f")));
      fp = d("fp");
    }
    std::string arglist;
    for (size_t i = 0; i < tc.vals.size(); i++) {
      arglist += fmt::format("{}i64 {}", i ? ", " : "", tc.vals[i]);
    }
    out.push_back(fmt::format("{} = call i64 {}({})", d("r"), fp, arglist));
    return out;
  }
  char ret_class = use.back();
  out.push_back(
      fmt::format("{} = icmp eq i32 {}, {}", d("ok"), tc.code, (s32)typed_signature_code(use)));
  out.push_back(fmt::format("{} = select i1 {}, ptr {}, ptr @g2c_adapt_{}", d("tg"), d("ok"), tc.tp,
                            sig_name(use)));
  if (m_opt.check_wide) {
    // GOAL2C_CHECK_WIDE: a 'p' argument with a nonzero upper half, to a callee whose typed entry
    // isn't the one expected, loses that half in the adapter. finish proves each 'p' argument
    // zero-extended; the runtime logs any that isn't.
    std::string lost = "false";
    for (size_t i = 0; i < tc.vals.size(); i++) {
      if (use[i] == 'p') {
        out.push_back(fmt::format("{} = lshr i64 {}, 32", d(fmt::format("hi{}", i)), tc.vals[i]));
        out.push_back(fmt::format("{} = icmp ne i64 {}, 0", d(fmt::format("nz{}", i)),
                                  d(fmt::format("hi{}", i))));
        out.push_back(fmt::format("{} = or i1 {}, {}", d(fmt::format("lo{}", i)), lost,
                                  d(fmt::format("nz{}", i))));
        lost = d(fmt::format("lo{}", i));
      }
    }
    out.push_back(fmt::format("{} = xor i1 {}, true", d("miss"), d("ok")));
    out.push_back(fmt::format("{} = and i1 {}, {}", d("lost"), lost, d("miss")));
    out.push_back(fmt::format("{} = trunc i64 {} to i32", d("cf"), tc.fv));
    out.push_back(fmt::format("call void @g2c_rt_wide_arg(i1 {}, i32 {})", d("lost"), d("cf")));
  }
  std::string arglist;
  for (size_t i = 0; i < tc.vals.size(); i++) {
    std::string v = tc.vals[i];
    if (use[i] != 'w') {
      v = d(fmt::format("a{}", i));
      out.push_back(fmt::format("{} = trunc i64 {} to i32", v, tc.vals[i]));
    }
    arglist += fmt::format("{} {}, ", typed_ll(use[i]), v);
  }
  // the function object last, for the adapter (the typed entry doesn't declare it)
  out.push_back(fmt::format("{} = trunc i64 {} to i32", d("f"), tc.fv));
  arglist += fmt::format("i32 {}", d("f"));
  if (ret_class == 'w') {
    out.push_back(fmt::format("{} = call i64 {}({})", d("r"), d("tg"), arglist));
  } else {
    out.push_back(fmt::format("{} = call i32 {}({})", d("c"), d("tg"), arglist));
    out.push_back(
        fmt::format("{} = {} i32 {} to i64", d("r"), ret_class == 'f' ? "sext" : "zext", d("c")));
  }
  return out;
}

bool LLFunctionWriter::has_q_signature() const {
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

std::string LLFunctionWriter::finish(const std::string& name) {
  param_is_q.clear();
  for (auto* p : params) {
    if (is_q(p)) {
      param_is_q.push_back(true);
    } else if (is_gpr(p)) {
      param_is_q.push_back(false);
    } else {
      unsupported("parameter that isn't a GPR or 128-bit");
    }
  }
  ret_is_q = return_reg && is_q(return_reg);
  if (return_reg && !ret_is_q && !is_gpr(return_reg)) {
    unsupported("return that isn't a GPR or 128-bit");
  }
  // the typed convention: one class per parameter, then the return's
  if (!typed_sig.empty() &&
      (has_q_signature() || typed_sig.size() != params.size() + 2 || m_opt.gpr_bits != 64)) {
    typed_sig.clear();
  }
  bool typed = !typed_sig.empty();
  const char typed_ret = typed ? typed_sig.back() : 'w';

  // the return and the parameters' stores go in their own lists, then into the text
  int end_idx = (int)m_env->code().size();
  for (int target : m_label_targets) {
    if (target > end_idx) {
      unsupported(fmt::format("label outside the function ({})", target));
    }
  }
  current_ir = end_idx;
  std::string ret_val;
  if (return_reg) {
    ret_val = ret_is_q ? read_q(return_reg, kQ) : read(return_reg);
  }
  size_t ret_start = 0;
  for (size_t i = 0; i < m_body.size(); i++) {
    if (m_body[i].first == end_idx) {
      ret_start = i;
      break;
    }
  }
  std::vector<std::string> ret_lines;
  if (return_reg) {
    for (size_t i = ret_start; i < m_body.size(); i++) {
      ret_lines.push_back(m_body[i].second);
    }
    m_body.resize(ret_start);
  }
  // the parameters' stores, from the typed entry's i32 arguments (typed_entry) or the 64-bit ones
  auto make_param_lines = [&](bool typed_entry) {
    std::vector<std::string> lines;
    size_t before = m_body.size();
    current_ir = -1;
    for (size_t i = 0; i < params.size(); i++) {
      std::string a = fmt::format("%a{}", i);
      if (param_is_q[i]) {
        write_q(params[i], a, kQ);
      } else if (typed_entry && typed_sig[i] != 'w') {
        write(params[i], to_gpr(a, "i32", typed_sig[i] == 'f'));
      } else {
        write(params[i], a);
      }
    }
    for (size_t i = before; i < m_body.size(); i++) {
      lines.push_back(m_body[i].second);
    }
    m_body.resize(before);
    return lines;
  };

  // the body, without indentation: labels end with ':', comments start with ';'
  auto assemble = [&](const std::vector<std::string>& param_lines) {
    std::vector<std::string> code;
    // every register is zero at entry, as goal2c's C locals are
    for (auto& [id, t] : m_vars) {
      code.push_back(fmt::format("store {} zeroinitializer, ptr %v{}", t, id));
    }
    for (auto& l : param_lines) {
      code.push_back(l);
    }
    int last_ir = -2;
    for (auto& [ir_idx, text] : m_body) {
      if (ir_idx != last_ir) {
        if (ir_idx >= 0 && ir_idx < end_idx) {
          if (m_label_targets.count(ir_idx)) {
            code.push_back(fmt::format("br label %L{}", ir_idx));
            code.push_back(fmt::format("L{}:", ir_idx));
          }
          code.push_back(fmt::format("; {}", one_line(m_env->code().at(ir_idx)->print())));
        }
        last_ir = ir_idx;
      }
      if (text.rfind(kTypedCallMark, 0) == 0) {
        for (auto& l : expand_typed_call(std::atoi(text.c_str() + strlen(kTypedCallMark)))) {
          code.push_back(l);
        }
      } else if (!text.empty()) {
        code.push_back(text);
      }
    }
    code.push_back(fmt::format("br label %L{}", end_idx));
    code.push_back(fmt::format("L{}:", end_idx));
    for (auto& l : ret_lines) {
      if (!l.empty()) {
        code.push_back(l);
      }
    }
    std::string rv = ret_val;
    if (!return_reg) {
      // what goalc leaves in the return register (track_return_reg)
      code.push_back(fmt::format("%x0.ret = load {}, ptr %x0", gpr()));
      rv = "%x0.ret";
    }
    if (typed && typed_ret != 'w') {
      code.push_back(fmt::format("%ret.t = trunc i64 {} to i32", rv));
      code.push_back("ret i32 %ret.t");
    } else {
      code.push_back(fmt::format("ret {} {}", return_reg && ret_is_q ? kQ : gpr(), rv));
    }
    return code;
  };

  // Pointer-like arguments in 32 bits, exactly. GOAL code passes 64-bit values through
  // pointer-typed parameters: collectables.gc gives part-tracker-init a handle (pid in the upper
  // half) as its (pointer process-drawable) argument, which it keeps in a uint64 for a callback's
  // handle->process; collide-shape-rider.gc gives add-rider! a handle as its process-drawable.
  // Truncated, the pid is gone (the finalboss-fight replay's DMA differed: particles that stopped
  // following a pickup). So, until nothing changes:
  // - a call's 'p' argument is 'w' unless its value is proven zero-extended (LLVMNarrow's
  //   classes): the callee's 64-bit entry (through the adapter) then gets all of it;
  // - this function's 'p' parameter is 'w' if the body, given all 64 bits, can't be narrowed
  //   there (something reads the upper half). Callers that expect 'p' there see another
  //   signature code and go through the adapter, with all 64 bits by the rule above.
  auto vars_i64 = [&](NarrowInput& in) {
    for (auto& [id, t] : m_vars) {
      if (t == "i64") {
        in.candidates.insert(id);
      }
    }
  };
  for (;;) {
    bool changed = false;
    if (!m_typed_calls.empty()) {
      for (auto& tc : m_typed_calls) {
        tc.use = tc.sig;
      }
      auto analysis = assemble(make_param_lines(typed));
      NarrowInput in;
      in.lines = &analysis;
      in.ptr32 = m_opt.ptr32;
      vars_i64(in);
      std::vector<std::pair<int, int>> asked;  // (call, argument)
      for (size_t k = 0; k < m_typed_calls.size(); k++) {
        auto& tc = m_typed_calls[k];
        for (size_t i = 0; i < tc.vals.size(); i++) {
          if (tc.sig[i] == 'p') {
            in.query.push_back(tc.vals[i]);
            asked.push_back({(int)k, (int)i});
          }
        }
      }
      std::vector<u8> classes;
      in.query_classes = &classes;
      in.taken_unknown = true;
      static const bool debug_wide = std::getenv("GOAL2C_DEBUG_WIDE") != nullptr;
      std::vector<std::string> before;
      if (debug_wide) {
        before = analysis;
      }
      narrow_registers(in);
      for (size_t q = 0; q < asked.size(); q++) {
        if (!(classes[q] & kNarrowZ)) {
          m_typed_calls[asked[q].first].use[asked[q].second] = 'w';
          if (debug_wide) {
            debug_wide_arg(before, m_typed_calls[asked[q].first].vals[asked[q].second]);
          }
        }
      }
    }
    if (typed && std::find(typed_sig.begin(), typed_sig.end() - 2, 'p') != typed_sig.end() - 2) {
      auto analysis = assemble(make_param_lines(false));
      NarrowInput in;
      in.lines = &analysis;
      in.ptr32 = m_opt.ptr32;
      vars_i64(in);
      auto narrowed = narrow_registers(in);
      for (size_t i = 0; i < params.size(); i++) {
        if (typed_sig[i] != 'p') {
          continue;
        }
        int id = params[i]->ireg().id;
        auto vt = m_vars.find(id);
        if (vt != m_vars.end() && vt->second == "i64" && !narrowed.count(id)) {
          typed_sig[i] = 'w';
          m_file->wide_pointer_args++;
          changed = true;
        }
      }
      if (!typed_signature_useful(typed_sig)) {
        typed_sig.clear();
        typed = false;
      }
    }
    if (!changed) {
      break;
    }
  }
  for (auto& tc : m_typed_calls) {
    for (size_t i = 0; i + 2 < tc.sig.size(); i++) {
      m_file->wide_call_args += tc.sig[i] == 'p' && tc.use[i] == 'w';
    }
    if (typed_signature_useful(tc.use)) {
      m_file->typed_sigs.insert(tc.use);
    }
  }
  std::vector<std::string> code = assemble(make_param_lines(typed));

  auto var_types = m_vars;
  if (m_opt.narrow && m_opt.gpr_bits == 64) {
    NarrowInput in;
    in.lines = &code;
    in.ptr32 = m_opt.ptr32;
    for (auto& [id, t] : m_vars) {
      if (t == "i64") {
        in.candidates.insert(id);
        auto pit = m_var_ptr.find(id);
        if (m_opt.narrow_types && pit != m_var_ptr.end() && pit->second) {
          in.assumed[id] = kNarrowS | kNarrowZ;
        }
      }
    }
    NarrowStats st;
    for (auto& [id, kind] : narrow_registers(in, &st)) {
      (void)kind;
      var_types[id] = "i32";
    }
    m_file->narrow_stats[0] += st.candidates;
    m_file->narrow_stats[1] += st.by_value;
    m_file->narrow_stats[2] += st.by_use;
    m_file->narrow_stats[3] += st.by_type;
  }

  std::string out;
  if (typed) {
    out += fmt::format("define internal {} @{}__t(", typed_ll(typed_ret), name);
    for (size_t i = 0; i < params.size(); i++) {
      out += fmt::format("{}{} %a{}", i ? ", " : "", typed_ll(typed_sig[i]), i);
    }
  } else {
    out += fmt::format("define internal {} @{}(", ret_is_q ? kQ : gpr(), name);
    for (size_t i = 0; i < params.size(); i++) {
      out += fmt::format("{}{} %a{}", i ? ", " : "", param_is_q[i] ? kQ : gpr(), i);
    }
  }
  out += ") nounwind {\nentry:\n";
  out += "  %mem = load ptr, ptr @g2c_mem\n";
  if (m_stack_bytes) {
    out += fmt::format("  %g2c_stk = alloca [{} x i8], align 16\n", m_stack_bytes);
  }
  for (auto& e : m_entry) {
    out += "  " + e + "\n";
  }
  for (auto& [id, t] : var_types) {
    out += fmt::format("  %v{} = alloca {}, align {}\n", id, t,
                       t == kQ || t == kI128 ? 16 : (t == "i32" || t == "float" ? 4 : 8));
  }
  for (auto& l : code) {
    bool is_label = !l.empty() && l.back() == ':' && l[0] != ';';
    out += (is_label ? "" : "  ") + l + "\n";
  }
  out += "}\n";
  if (!return_reg) {
    // %x0 (see track_return_reg): GOAL's first argument register at entry
    std::string init = !params.empty() && !param_is_q[0] ? "%a0" : "0";
    std::string widen;
    if (typed && !params.empty() && typed_sig[0] != 'w') {
      // a typed entry's i32 argument, widened as the parameter's register is
      widen = fmt::format("  %x0.a = {} i32 %a0 to i64\n", typed_sig[0] == 'f' ? "sext" : "zext");
      init = "%x0.a";
    }
    auto at = out.find("entry:\n");
    out.insert(at + 7, fmt::format("{}  %x0 = alloca {}, align 8\n  store {} {}, ptr %x0\n", widen,
                                   gpr(), gpr(), init));
  }
  return out;
}

void LLFunctionWriter::track_return_reg(int ireg_id) {
  auto it = m_vars.find(ireg_id);
  if (it != m_vars.end() && it->second == gpr()) {
    auto v = emit(fmt::format("load {}, ptr %v{}", gpr(), ireg_id));
    line(fmt::format("store {} {}, ptr %x0", gpr(), v));
  }
}

///////////////////////////
// whole file
///////////////////////////

namespace {

struct TranslatedFunction {
  std::string text;
  int nargs = 0;
  std::vector<bool> param_is_q;
  bool ret_is_q = false;
  bool has_q = false;
  bool writes_pp = false;
  bool kernel_jump = false;
  std::string typed_sig;
};

TranslatedFunction translate_function(FunctionEnv* fe,
                                      const std::string& name,
                                      LLFunctionWriter::FileState* file,
                                      const LLOptions& opt) {
  if (fe->is_asm_func) {
    unsupported("asm-func");
  }
  LLFunctionWriter w(fe, file, opt);
  w.check_constraints();
  w.tracks_return_reg = !has_return_value(fe);
  if (opt.typed_calls && opt.types && !opt.mixed) {
    auto sig = typed_signature(opt.types, fe->lambda_type, fe->method_of_type_name);
    if (typed_signature_useful(sig)) {
      w.typed_sig = sig;
    }
  }
  auto& code = fe->code();
  for (size_t i = 0; i < code.size(); i++) {
    w.begin_ir((int)i);
    code[i]->do_codegen_llvm(w);
    if (w.tracks_return_reg) {
      for (int id : return_reg_writes(fe, (int)i, file->isa)) {
        w.track_return_reg(id);
      }
    }
  }
  TranslatedFunction r;
  r.text = w.finish(name);
  r.nargs = (int)w.params.size();
  r.param_is_q = w.param_is_q;
  r.ret_is_q = w.ret_is_q;
  r.has_q = w.has_q_signature();
  r.writes_pp = w.writes_pp();
  r.kernel_jump = w.kernel_jump();
  r.typed_sig = w.typed_sig;
  return r;
}

//! name(i64...): the 64-bit entry of a function with a typed one (name__t), for the runtime and
//! callers that don't know its type.
std::string typed_wrapper(const std::string& name, const std::string& sig) {
  size_t n = sig.size() - 2;
  char rc = sig.back();
  std::string out = fmt::format("define internal i64 @{}(", name);
  for (size_t i = 0; i < n; i++) {
    out += fmt::format("{}i64 %a{}", i ? ", " : "", i);
  }
  out += ") nounwind {\n";
  std::string args;
  for (size_t i = 0; i < n; i++) {
    if (sig[i] == 'w') {
      args += fmt::format("{}i64 %a{}", i ? ", " : "", i);
    } else {
      out += fmt::format("  %x{} = trunc i64 %a{} to i32\n", i, i);
      args += fmt::format("{}i32 %x{}", i ? ", " : "", i);
    }
  }
  // Not inlined: the body stays once, in name__t. Not a tail call either: a tail call writes the
  // typed arguments that go on the stack into this function's own incoming argument area, and the
  // runtime calls 64-bit entries with fewer arguments than they declare (vk_call_on_stack passes
  // 3), so that area can be past the top of the stack.
  out += fmt::format("  %r = notail call {} @{}__t({}) noinline\n", typed_ll(rc), name, args);
  if (rc == 'w') {
    out += "  ret i64 %r\n}\n\n";
  } else {
    out +=
        fmt::format("  %w = {} i32 %r to i64\n  ret i64 %w\n}}\n\n", rc == 'f' ? "sext" : "zext");
  }
  return out;
}

//! g2c_adapt_<sig>(typed args..., i32 f): a typed call to a function object without that typed
//! entry calls its 64-bit entry.
std::string typed_adapter(const std::string& sig, bool native_check) {
  size_t n = sig.size() - 2;
  char rc = sig.back();
  std::string out = fmt::format("define internal {} @g2c_adapt_{}(", typed_ll(rc), sig_name(sig));
  for (size_t i = 0; i < n; i++) {
    out += fmt::format("{} %a{}, ", typed_ll(sig[i]), i);
  }
  out += "i32 %f) noinline nounwind {\n";
  out += "  %mem = load ptr, ptr @g2c_mem\n";
  out += "  %fz = zext i32 %f to i64\n";
  out += "  %fo = getelementptr i8, ptr %mem, i64 %fz\n";
  out += "  %p = load ptr, ptr %fo\n";
  std::string fp = "%p";
  if (native_check) {
    out += "  %pc = call ptr @g2c_native_fn(ptr %p, i32 %f)\n";
    fp = "%pc";
  }
  std::string args;
  for (size_t i = 0; i < n; i++) {
    if (sig[i] == 'w') {
      args += fmt::format("{}i64 %a{}", i ? ", " : "", i);
    } else {
      out += fmt::format("  %x{} = {} i32 %a{} to i64\n", i, sig[i] == 'f' ? "sext" : "zext", i);
      args += fmt::format("{}i64 %x{}", i ? ", " : "", i);
    }
  }
  out += fmt::format("  %r = call i64 {}({})\n", fp, args);
  if (rc == 'w') {
    out += "  ret i64 %r\n}\n\n";
  } else {
    out += "  %t = trunc i64 %r to i32\n  ret i32 %t\n}\n\n";
  }
  return out;
}

//! name__q(g8, q8, qret), as goal2c's: GPR arguments from g8, 128-bit ones from q8, the 128-bit
//! return to *qret.
std::string q_wrapper(const std::string& name, const TranslatedFunction& tf, const LLOptions& o) {
  std::string gpr = o.gpr_bits == 32 ? "i32" : "i64";
  std::string out =
      fmt::format("define internal {} @{}__q(ptr %g, ptr %q, ptr %qr) nounwind {{\n", gpr, name);
  std::string args;
  int gi = 0, qi = 0, t = 0;
  for (size_t i = 0; i < tf.param_is_q.size(); i++) {
    if (tf.param_is_q[i]) {
      out += fmt::format("  %p{} = getelementptr <4 x float>, ptr %q, i32 {}\n", t, qi++);
      out += fmt::format("  %x{} = load <4 x float>, ptr %p{}, align 16\n", t, t);
      args += fmt::format("{}<4 x float> %x{}", i ? ", " : "", t);
    } else {
      out += fmt::format("  %p{} = getelementptr i64, ptr %g, i32 {}\n", t, gi++);
      out += fmt::format("  %x{} = load i64, ptr %p{}\n", t, t);
      if (gpr == "i32") {
        out += fmt::format("  %y{} = trunc i64 %x{} to i32\n", t, t);
        args += fmt::format("{}i32 %y{}", i ? ", " : "", t);
      } else {
        args += fmt::format("{}i64 %x{}", i ? ", " : "", t);
      }
    }
    t++;
  }
  if (tf.ret_is_q) {
    out += fmt::format("  %r = call <4 x float> @{}({})\n", name, args);
    out += "  store <4 x float> %r, ptr %qr, align 16\n";
    out += fmt::format("  ret {} 0\n}}\n\n", gpr);
  } else {
    out += fmt::format("  %r = call {} @{}({})\n  ret {} %r\n}}\n\n", gpr, name, args, gpr);
  }
  return out;
}

//! name__arr(args8) for more than 6 GPR arguments, as goal2c's.
std::string arr_wrapper(const std::string& name, int nargs, const LLOptions& o) {
  std::string gpr = o.gpr_bits == 32 ? "i32" : "i64";
  std::string out = fmt::format("define internal {} @{}__arr(ptr %a) nounwind {{\n", gpr, name);
  std::string args;
  for (int i = 0; i < nargs; i++) {
    out += fmt::format("  %p{} = getelementptr i64, ptr %a, i32 {}\n", i, i);
    out += fmt::format("  %x{} = load i64, ptr %p{}\n", i, i);
    std::string v = fmt::format("%x{}", i);
    if (gpr == "i32") {
      out += fmt::format("  %y{} = trunc i64 %x{} to i32\n", i, i);
      v = fmt::format("%y{}", i);
    }
    args += fmt::format("{}{} {}", i ? ", " : "", gpr, v);
  }
  out += fmt::format("  %r = call {} @{}({})\n  ret {} %r\n}}\n\n", gpr, name, args, gpr);
  return out;
}

/*!
 * Helpers with goalc's edge cases (goal2c_rt.h's), for the backend that compiled the IR. They're
 * internal and always inlined; the optimizer drops the unused ones.
 */
std::string prelude(bool arm64) {
  std::string s;
  // 32-bit division: a zero divisor gives 0 (and the dividend as remainder on arm64, 0 on x86);
  // INT_MIN / -1 gives INT_MIN, remainder 0. The divisor is made safe first: LLVM's sdiv by 0 is
  // undefined behavior. On ARMv7 without a divider these are calls to __aeabi_idiv & co.
  s += R"(define internal i32 @g2c_idiv32(i32 %a, i32 %b) alwaysinline nounwind {
  %bz = icmp eq i32 %b, 0
  %am = icmp eq i32 %a, -2147483648
  %bm = icmp eq i32 %b, -1
  %ov = and i1 %am, %bm
  %bad = or i1 %bz, %ov
  %sb = select i1 %bad, i32 1, i32 %b
  %q = sdiv i32 %a, %sb
  %r = select i1 %bz, i32 0, i32 %q
  ret i32 %r
}
)";
  s += fmt::format(R"(define internal i32 @g2c_imod32(i32 %a, i32 %b) alwaysinline nounwind {{
  %bz = icmp eq i32 %b, 0
  %am = icmp eq i32 %a, -2147483648
  %bm = icmp eq i32 %b, -1
  %ov = and i1 %am, %bm
  %bad = or i1 %bz, %ov
  %sb = select i1 %bad, i32 1, i32 %b
  %m = srem i32 %a, %sb
  %r = select i1 %bz, i32 {}, i32 %m
  ret i32 %r
}}
define internal i32 @g2c_udiv32(i32 %a, i32 %b) alwaysinline nounwind {{
  %bz = icmp eq i32 %b, 0
  %sb = select i1 %bz, i32 1, i32 %b
  %q = udiv i32 %a, %sb
  %r = select i1 %bz, i32 0, i32 %q
  ret i32 %r
}}
define internal i32 @g2c_umod32(i32 %a, i32 %b) alwaysinline nounwind {{
  %bz = icmp eq i32 %b, 0
  %sb = select i1 %bz, i32 1, i32 %b
  %m = urem i32 %a, %sb
  %r = select i1 %bz, i32 {}, i32 %m
  ret i32 %r
}}
)",
                   arm64 ? "%a" : "0", arm64 ? "%a" : "0");
  // float -> int32, truncating: in range, fptosi; outside, x86 gives INT_MIN, arm64 saturates
  // and gives 0 for NaN (fptosi.sat). For one float (T = float, I = i32) and four (<4 x float>, <4
  // x i32>).
  auto f2i = [&](const std::string& name, const std::string& T, const std::string& I,
                 const std::string& B, const std::string& lo, const std::string& hi,
                 const std::string& imin, const std::string& imax, const std::string& zero) {
    if (arm64) {
      // exactly llvm.fptosi.sat, which ARMv7's vcvt.s32.f32 does in one instruction
      std::string sfx = T == "float" ? "i32.f32" : "v4i32.v4f32";
      return fmt::format(
          "define internal {I} @{name}({T} %f) alwaysinline nounwind {{\n"
          "  %r = call {I} @llvm.fptosi.sat.{sfx}({T} %f)\n  ret {I} %r\n}}\n",
          fmt::arg("I", I), fmt::arg("name", name), fmt::arg("T", T), fmt::arg("sfx", sfx));
    }
    (void)imax;
    (void)zero;
    std::string r = fmt::format(R"(define internal {I} @{name}({T} %f) alwaysinline nounwind {{
  %ge = fcmp oge {T} %f, {lo}
  %lt = fcmp olt {T} %f, {hi}
  %in = and {B} %ge, %lt
  %i = fptosi {T} %f to {I}
)",
                                fmt::arg("I", I), fmt::arg("name", name), fmt::arg("T", T),
                                fmt::arg("B", B), fmt::arg("lo", lo), fmt::arg("hi", hi));
    r += fmt::format("  %r = select {B} %in, {I} %i, {I} {imin}\n  ret {I} %r\n}}\n",
                     fmt::arg("B", B), fmt::arg("I", I), fmt::arg("imin", imin));
    return r;
  };
  auto splat = [](const std::string& t, const std::string& v) {
    return fmt::format("<{} {}, {} {}, {} {}, {} {}>", t, v, t, v, t, v, t, v);
  };
  s += f2i("g2c_f2i", "float", "i32", "i1", "0xC1E0000000000000", "0x41E0000000000000",
           "-2147483648", "2147483647", "0");
  s += f2i("g2c_qf2i", "<4 x float>", "<4 x i32>", "<4 x i1>", splat("float", "0xC1E0000000000000"),
           splat("float", "0x41E0000000000000"), splat("i32", "-2147483648"),
           splat("i32", "2147483647"), "zeroinitializer");
  // minss/maxss (x86): the second operand unless a < b (a > b); fmin/fmax (arm64): a NaN
  // operand quieted (the first first), and -0 below +0.
  auto minmax = [&](const std::string& name, bool is_min, const std::string& T,
                    const std::string& I, const std::string& B) {
    bool vec = T != "float";
    std::string izero = vec ? "zeroinitializer" : "0";
    std::string quiet = vec ? splat("i32", "4194304") : "4194304";
    std::string r = fmt::format(
        "define internal {T} @{name}({T} %a, {T} %b) alwaysinline "
        "nounwind {{\n  %c = fcmp {op} {T} %a, %b\n  %m = select {B} %c, "
        "{T} %a, {T} %b\n",
        fmt::arg("T", T), fmt::arg("name", name), fmt::arg("op", is_min ? "olt" : "ogt"),
        fmt::arg("B", B));
    if (!arm64) {
      return r + fmt::format("  ret {} %m\n}}\n", T);
    }
    r += fmt::format(R"(  %ai = bitcast {T} %a to {I}
  %bi = bitcast {T} %b to {I}
  %aq = or {I} %ai, {quiet}
  %bq = or {I} %bi, {quiet}
  %aqf = bitcast {I} %aq to {T}
  %bqf = bitcast {I} %bq to {T}
  %an = fcmp uno {T} %a, %a
  %bn = fcmp uno {T} %b, %b
  %eq = fcmp oeq {T} %a, %b
  %as = icmp slt {I} %ai, {izero}
  %e = select {B} %as, {T} {first}, {T} {second}
  %r1 = select {B} %eq, {T} %e, {T} %m
  %r2 = select {B} %bn, {T} %bqf, {T} %r1
  %r = select {B} %an, {T} %aqf, {T} %r2
  ret {T} %r
}}
)",
                     fmt::arg("T", T), fmt::arg("I", I), fmt::arg("B", B), fmt::arg("quiet", quiet),
                     fmt::arg("izero", izero), fmt::arg("first", is_min ? "%a" : "%b"),
                     fmt::arg("second", is_min ? "%b" : "%a"));
    return r;
  };
  s += minmax("g2c_fmin", true, "float", "i32", "i1");
  s += minmax("g2c_fmax", false, "float", "i32", "i1");
  s += minmax("g2c_qfmin", true, "<4 x float>", "<4 x i32>", "<4 x i1>");
  s += minmax("g2c_qfmax", false, "<4 x float>", "<4 x i32>", "<4 x i1>");
  return s;
}

}  // namespace

LLFileResult emit_file_llvm(FileEnv* env,
                            const std::string& obj_name,
                            const StaticLocations& statics,
                            const FunctionLocations& func_locs,
                            const std::vector<u8>& object_data,
                            emitter::InstructionSet isa,
                            const LLOptions& opt) {
  LLFileResult result;
  LLFunctionWriter::FileState state;
  state.isa = isa;
  state.sym_value_offset = opt.sym_value_offset;
  for (size_t i = 0; i < env->statics().size(); i++) {
    state.static_idx[env->statics()[i].get()] = (int)i;
  }
  std::string gpr = opt.gpr_bits == 32 ? "i32" : "i64";
  std::string functions;
  struct TableEntry {
    std::string goal_name, name;
    int nargs;
    bool has_q;
    bool writes_pp;
    bool kernel_jump;
    FunctionLocation loc;
    // only in the native file (the all-native runtime, as the C's #ifndef G2C_PC_MIXED): the
    // top level, and untranslated functions (no function, so the runtime can put its own there)
    bool top_level = false;
    bool untranslated = false;
    std::string typed_sig;  // the typed convention's signature, if it has a typed entry
  };
  std::vector<TableEntry> table;
  std::set<std::string> used_names;
  auto location = [&](const FunctionEnv* fe) {
    auto lit = func_locs.find(fe);
    return lit != func_locs.end() ? lit->second : FunctionLocation{};
  };

  const FunctionEnv* top = &env->top_level_function();
  for (auto& fe_ptr : env->functions()) {
    FunctionEnv* fe = fe_ptr.get();
    // In desktop mixed mode the top level runs in goalc's code (functions are replaced after it
    // runs); the all-native runtime runs it from here, flagged G2C_FN_TOP_LEVEL.
    const bool is_top = fe == top;
    if (is_top && opt.mixed) {
      continue;
    }
    auto goal_name = is_top ? std::string("(top-level)") : function_goal_name(fe);
    auto name = mangle(goal_name);
    while (used_names.count(name)) {
      name += "_";
    }
    used_names.insert(name);

    auto state_backup = state;
    state.in_debug_segment = location(fe).seg == DEBUG_SEGMENT && func_locs.count(fe);
    try {
      auto tf = translate_function(fe, name, &state, opt);
      functions += fmt::format("; {}\n", one_line(goal_name));
      functions += tf.text + "\n";
      if (!tf.typed_sig.empty()) {
        functions += typed_wrapper(name, tf.typed_sig);
        result.typed_functions++;
      }
      if (tf.has_q) {
        functions += q_wrapper(name, tf, opt);
      } else if (tf.nargs > 6) {
        functions += arr_wrapper(name, tf.nargs, opt);
      }
      TableEntry entry{goal_name,    name,           tf.nargs,    tf.has_q,
                       tf.writes_pp, tf.kernel_jump, location(fe)};
      entry.typed_sig = tf.typed_sig;
      entry.top_level = is_top;
      table.push_back(entry);
      if (!is_top) {
        result.translated.push_back(goal_name);
      }
    } catch (Unsupported& e) {
      state = state_backup;
      if (is_top) {
        result.top_level_skipped = e.what();
      } else {
        result.skipped.push_back(fmt::format("{}: {}", goal_name, e.what()));
      }
      functions +=
          fmt::format("; NOT TRANSLATED: {} -- {}\n\n", one_line(goal_name), one_line(e.what()));
      if (!opt.mixed) {
        // the all-native runtime still gets its name and place
        TableEntry entry{goal_name, name, 0, false, false, false, location(fe)};
        entry.top_level = is_top;
        entry.untranslated = true;
        table.push_back(entry);
      }
    }
  }

  u32 seg_sizes[3] = {0, 0, 0};
  if (object_data.size() >= 64 && memcmp(object_data.data(), "GOAL", 4) == 0) {
    for (int seg = 0; seg < 3; seg++) {
      memcpy(&seg_sizes[seg], object_data.data() + 40 + 8 * seg + 4, 4);
    }
  } else {
    throw std::runtime_error("goal2ll: generated object without a v3 header");
  }

  std::vector<std::string> strings;
  auto str = [&](const std::string& s) {
    strings.push_back(s);
    return fmt::format("@.str.{}", strings.size() - 1);
  };

  auto file = mangle(obj_name);
  std::string out;
  out += fmt::format("; Generated by goal2c (LLVM IR{}{}) from {}. Do not edit.\n",
                     opt.mixed ? ", desktop mixed mode" : "",
                     opt.gpr_bits == 32 ? ", 32-bit GPRs" : "", obj_name);
  out += "%g2c_func_entry = type { ptr, ptr, i32, ptr, ptr, i32, i32, i32, i32, ptr, i32 }\n";
  out += "%g2c_file_info = type { ptr, ptr, ptr, [3 x i32] }\n\n";
  out += "@g2c_mem = external global ptr\n@g2c_pp_ptr = external global ptr\n";
  out += "declare i32 @g2c_rt_symbol(ptr) nounwind\n";
  out += "declare i32 @g2c_rt_static(ptr, i32, i32) nounwind\n";
  if (opt.mixed) {
    out += "declare i64 @g2c_host_call(i32, i32, ptr) nounwind\n";
    out += "declare i64 @g2c_host_call_q(i32, ptr, ptr, ptr) nounwind\n";
  }
  out += "declare float @llvm.sqrt.f32(float)\n";
  out += "declare void @llvm.debugtrap()\n";
  if (!opt.mixed) {
    out += "declare void @g2c_rt_break() nounwind\n";
  }
  if (opt.native_check && !opt.mixed) {
    out += "declare i32 @g2c_rt_symbol_debug(ptr) nounwind\n";
  }
  out += "declare void @g2c_rt_jr(i32, i64, i64, i64, i64, i64, i64) noreturn nounwind\n";
  out += "declare <4 x float> @llvm.sqrt.v4f32(<4 x float>)\n";
  out += "declare ptr @llvm.frameaddress.p0(i32)\n";
  out += "declare <16 x i16> @llvm.smax.v16i16(<16 x i16>, <16 x i16>)\n";
  out += "declare <16 x i16> @llvm.smin.v16i16(<16 x i16>, <16 x i16>)\n";
  out += "declare i32 @llvm.fptosi.sat.i32.f32(float)\n";
  out += "declare <4 x i32> @llvm.fptosi.sat.v4i32.v4f32(<4 x float>)\n\n";

  std::vector<std::string> sym_names(state.symbols.size());
  for (auto& [name, idx] : state.symbols) {
    sym_names.at(idx) = name;
  }
  out += fmt::format("@g2c_sym = internal global [{} x i32] zeroinitializer\n",
                     std::max<size_t>(1, sym_names.size()));
  out += fmt::format("@g2c_static = internal global [{} x i32] zeroinitializer\n",
                     std::max<size_t>(1, env->statics().size()));
  out += fmt::format("@g2c_fn = internal global [{} x i32] zeroinitializer\n\n",
                     std::max<size_t>(1, state.func_addr_idx.size()));
  out += prelude(isa == emitter::InstructionSet::ARM64) + "\n";
  if (opt.check_wide) {
    out += "declare void @g2c_rt_wide_arg(i1, i32) nounwind\n";
  }
  if (opt.native_check && !opt.mixed) {
    // G2C_NATIVE_CHECK's g2c_native_fn: a native pointer outside the range of the natives the
    // runtime installed is a function object without native code
    out +=
        "@g2c_native_lo = external global ptr\n"
        "@g2c_native_hi = external global ptr\n"
        "declare ptr @g2c_rt_bad_call(i32) nounwind\n"
        "define internal ptr @g2c_native_fn(ptr %p, i32 %f) alwaysinline nounwind {\n"
        "  %lo = load ptr, ptr @g2c_native_lo\n"
        "  %hi = load ptr, ptr @g2c_native_hi\n"
        "  %pi = ptrtoint ptr %p to i64\n"
        "  %loi = ptrtoint ptr %lo to i64\n"
        "  %hii = ptrtoint ptr %hi to i64\n"
        "  %d = sub i64 %pi, %loi\n"
        "  %r = sub i64 %hii, %loi\n"
        "  %bad = icmp ugt i64 %d, %r\n"
        "  br i1 %bad, label %b, label %ok\n"
        "ok:\n"
        "  ret ptr %p\n"
        "b:\n"
        "  %q = call ptr @g2c_rt_bad_call(i32 %f)\n"
        "  ret ptr %q\n"
        "}\n\n";
  }

  for (auto& sig : state.typed_sigs) {
    out += typed_adapter(sig, opt.native_check && !opt.mixed);
  }
  result.typed_call_sigs = (int)state.typed_sigs.size();
  result.wide_pointer_args = state.wide_pointer_args;
  result.wide_call_args = state.wide_call_args;

  // link: resolve symbols, statics and function objects
  out += fmt::format("define void @{}_link() nounwind {{\n", file);
  int t = 0;
  for (size_t i = 0; i < sym_names.size(); i++) {
    // a symbol only the debug segment's functions use: in the all-native runtime,
    // g2c_rt_symbol_debug (goal2c_rt.h)
    bool debug_only = opt.native_check && !opt.mixed && !state.loaded_symbols.count(sym_names[i]);
    out += fmt::format("  %t{} = call i32 @{}(ptr {})\n", t,
                       debug_only ? "g2c_rt_symbol_debug" : "g2c_rt_symbol", str(sym_names[i]));
    out += fmt::format("  %p{} = getelementptr i32, ptr @g2c_sym, i32 {}\n", t, i);
    out += fmt::format("  store i32 %t{}, ptr %p{}\n", t, t);
    t++;
  }
  auto obj_str = str(obj_name);
  for (int i : state.used_statics) {
    auto* obj = env->statics().at(i).get();
    auto it = statics.find(obj);
    if (it == statics.end() || it->second.second < 0) {
      throw std::runtime_error(
          fmt::format("goal2ll: unknown location of static {} of {}", i, obj_name));
    }
    out += fmt::format("  %t{} = call i32 @g2c_rt_static(ptr {}, i32 {}, i32 {})\n", t, obj_str,
                       it->second.first, it->second.second);
    out += fmt::format("  %p{} = getelementptr i32, ptr @g2c_static, i32 {}\n", t, i);
    out += fmt::format("  store i32 %t{}, ptr %p{}\n", t, t);
    t++;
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
          fmt::format("goal2ll: unknown location of function {} of {}", fe->name(), obj_name));
    }
    out += fmt::format("  %t{} = call i32 @g2c_rt_static(ptr {}, i32 {}, i32 {}) ; {}\n", t,
                       obj_str, it->second.seg, it->second.offset, one_line(fe->name()));
    out += fmt::format("  %p{} = getelementptr i32, ptr @g2c_fn, i32 {}\n", t, idx);
    out += fmt::format("  store i32 %t{}, ptr %p{}\n", t, t);
    t++;
  }
  out += "  ret void\n}\n\n";
  out += functions;

  // {name, fn, nargs, fn_arr, fn_q, flags, seg, offset, length, fn_typed, typed_sig}
  out += fmt::format("@{}_funcs = constant [{} x %g2c_func_entry] [\n", file, table.size() + 1);
  for (auto& e : table) {
    // goal2c_rt.h's G2C_FN_WRITES_PP (1), G2C_FN_TOP_LEVEL (2), G2C_FN_UNTRANSLATED (4) and
    // G2C_FN_KERNEL_JUMP (8)
    int flags = (e.writes_pp ? 1 : 0) | (e.top_level ? 2 : 0) | (e.untranslated ? 4 : 0) |
                (e.kernel_jump ? 8 : 0);
    out += fmt::format(
        "  %g2c_func_entry {{ ptr {}, ptr {}, i32 {}, ptr {}, ptr {}, i32 {}, i32 {}, i32 {}, "
        "i32 {}, ptr {}, i32 {} }},\n",
        str(e.goal_name), e.untranslated ? std::string("null") : "@" + e.name, e.nargs,
        (!e.untranslated && !e.has_q && e.nargs > 6) ? "@" + e.name + "__arr" : std::string("null"),
        (!e.untranslated && e.has_q) ? "@" + e.name + "__q" : std::string("null"), flags, e.loc.seg,
        e.loc.offset, e.loc.length,
        (!e.untranslated && !e.typed_sig.empty()) ? "@" + e.name + "__t" : std::string("null"),
        (!e.untranslated && !e.typed_sig.empty()) ? (s32)typed_signature_code(e.typed_sig) : 0);
  }
  out += "  %g2c_func_entry zeroinitializer\n]\n";
  out += fmt::format(
      "@{}_info = constant %g2c_file_info {{ ptr {}, ptr @{}_link, ptr @{}_funcs, [3 x i32] "
      "[i32 {}, i32 {}, i32 {}] }}\n\n",
      file, obj_str, file, file, seg_sizes[0], seg_sizes[1], seg_sizes[2]);
  for (size_t i = 0; i < strings.size(); i++) {
    out += fmt::format("@.str.{} = private unnamed_addr constant [{} x i8] {}\n", i,
                       strings[i].size() + 1, ll_cstring(strings[i]));
  }
  result.ir = out;
  for (int i = 0; i < 4; i++) {
    result.narrow_stats[i] = state.narrow_stats[i];
  }
  return result;
}

}  // namespace goal2c

///////////////////////////
// IR -> LLVM IR
///////////////////////////
using goal2c::LLFunctionWriter;
using goal2c::unsupported;

namespace {
constexpr const char* kQ = "<4 x float>";
constexpr const char* kI128 = "i128";

//! dest = src across classes, as goalc's moves (see CFunctionWriter::reg_set).
void ll_reg_set(LLFunctionWriter& w, const RegVal* dest, const RegVal* src) {
  if (dest->ireg().id == src->ireg().id && w.type(dest) == w.type(src)) {
    return;
  }
  if ((w.is_gpr(dest) && w.is_gpr(src)) || (w.is_float(dest) && w.is_float(src))) {
    w.write(dest, w.read(src));
  } else if (w.is_float(dest) && w.is_gpr(src)) {
    // movd xmm, r32: the low 32 bits
    auto lo = w.from_gpr(w.read(src), "i32");
    w.write(dest, w.emit(fmt::format("bitcast i32 {} to float", lo)));
  } else if (w.is_gpr(dest) && w.is_float(src)) {
    // movd r32, xmm + movsx: sign-extended, as mfc1 on the PS2
    auto bits = w.emit(fmt::format("bitcast float {} to i32", w.read(src)));
    w.write(dest, w.to_gpr(bits, "i32", true));
  } else if (w.is_q(dest) && w.is_q(src)) {
    w.write_q(dest, w.read(src), w.type(src));
  } else if (w.is_float(dest) && w.is_q(src)) {
    w.write(dest, w.emit(fmt::format("extractelement <4 x float> {}, i32 0", w.read_q(src, kQ))));
  } else if (w.is_q(dest) && w.is_float(src)) {
    // movss reg, reg: only element 0, the rest of dest stays
    auto d = w.read_q(dest, kQ);
    auto r = w.emit(fmt::format("insertelement <4 x float> {}, float {}, i32 0", d, w.read(src)));
    w.write_q(dest, r, kQ);
  } else if (w.is_q(dest) && w.is_gpr(src)) {
    // movq xmm, r64: the low 64 bits, the rest zero
    auto r = w.emit(fmt::format("zext {} {} to i128", w.gpr(), w.read(src)));
    w.write_q(dest, r, kI128);
  } else if (w.is_gpr(dest) && w.is_q(src)) {
    auto q = w.read_q(src, kI128);
    w.write(dest, w.emit(fmt::format("trunc i128 {} to {}", q, w.gpr())));
  } else {
    unsupported("move between unsupported classes");
  }
}

std::string shuffle_mask(const std::vector<int>& idx) {
  std::string m = "<";
  for (size_t i = 0; i < idx.size(); i++) {
    m += fmt::format("{}i32 {}", i ? ", " : "", idx[i]);
  }
  return m + ">";
}

std::string splat(const std::string& t, int n, const std::string& v) {
  std::string m = "<";
  for (int i = 0; i < n; i++) {
    m += fmt::format("{}{} {}", i ? ", " : "", t, v);
  }
  return m + ">";
}
}  // namespace

void IR::do_codegen_llvm(LLFunctionWriter& w) {
  (void)w;
  unsupported("unsupported IR instruction: " + print());
}

void IR_ValueReset::do_codegen_llvm(LLFunctionWriter& w) {
  if (w.current_ir == 0) {
    for (auto* rv : m_args) {
      if (w.is_pp(rv)) {
        continue;  // self in behaviors arrives in pp, not as an argument
      }
      w.params.push_back(rv);
    }
  }
}

void IR_Null::do_codegen_llvm(LLFunctionWriter& w) {
  (void)w;
}

void IR_Nop::do_codegen_llvm(LLFunctionWriter& w) {
  (void)w;
}

void IR_LoadConstant64::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("load-constant to a register that isn't a GPR");
  }
  w.write(m_dest, w.gpr_const(m_value));
}

void IR_LoadSymbolPointer::do_codegen_llvm(LLFunctionWriter& w) {
  auto sym = w.symbol(m_name);
  if (w.is_gpr(m_dest)) {
    w.write(m_dest, w.to_gpr(sym, "i32", false));
  } else if (w.is_float(m_dest)) {
    w.write(m_dest, w.emit(fmt::format("bitcast i32 {} to float", sym)));
  } else if (w.is_q(m_dest)) {
    w.write_q(m_dest, w.emit(fmt::format("zext i32 {} to i128", sym)), kI128);
  } else {
    unsupported("symbol pointer to a register of unknown class");
  }
}

void IR_GetSymbolValue::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("symbol value to a register that isn't a GPR");
  }
  auto sym = w.symbol_value_addr(m_src->name());
  auto v = w.emit(fmt::format("load i32, ptr {}, align 1", w.mem_ptr(w.to_gpr(sym, "i32", false))));
  w.write(m_dest, w.to_gpr(v, "i32", m_sext));
}

void IR_SetSymbolValue::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_src)) {
    unsupported("set! of a symbol from a register that isn't a GPR");
  }
  auto v = w.from_gpr(w.read(m_src), "i32");
  auto sym = w.symbol_value_addr(m_dest->name());
  w.line(fmt::format("store i32 {}, ptr {}, align 1", v, w.mem_ptr(w.to_gpr(sym, "i32", false))));
}

void IR_RegSet::do_codegen_llvm(LLFunctionWriter& w) {
  ll_reg_set(w, m_dest, m_src);
}

void IR_Return::do_codegen_llvm(LLFunctionWriter& w) {
  if (w.return_reg && w.return_reg->ireg().id != m_return_reg->ireg().id) {
    unsupported("several different return registers");
  }
  w.return_reg = m_return_reg;
  if (m_value->ireg().id != m_return_reg->ireg().id) {
    ll_reg_set(w, m_return_reg, m_value);
  }
}

void IR_GotoLabel::do_codegen_llvm(LLFunctionWriter& w) {
  ASSERT(m_resolved);
  w.jump(w.label(m_dest->idx));
}

void IR_ConditionalBranch::do_codegen_llvm(LLFunctionWriter& w) {
  ASSERT(m_resolved);
  std::string cond;
  if (condition.is_float) {
    if (condition.is_signed) {
      unsupported("signed float compare (goalc doesn't generate it)");
    }
    if (!w.is_float(condition.a) || !w.is_float(condition.b)) {
      unsupported("float compare of registers that aren't floats");
    }
    // as G2C_FEQ & co.: x86 (comiss, unsigned jumps): a NaN makes EQ, LT, LE true; arm64 (fcmp,
    // signed conditions): the same except EQ false and NE true
    const char* op = nullptr;
    switch (condition.kind) {
      case ConditionKind::EQUAL:
        op = w.sem_arm64() ? "oeq" : "ueq";
        break;
      case ConditionKind::NOT_EQUAL:
        op = w.sem_arm64() ? "une" : "one";
        break;
      case ConditionKind::LT:
        op = "ult";
        break;
      case ConditionKind::LEQ:
        op = "ule";
        break;
      case ConditionKind::GT:
        op = "ogt";
        break;
      case ConditionKind::GEQ:
        op = "oge";
        break;
      default:
        unsupported("invalid condition");
    }
    auto a = w.read(condition.a);
    auto b = w.read(condition.b);
    cond = w.emit(fmt::format("fcmp {} float {}, {}", op, a, b));
  } else {
    if (!w.is_gpr(condition.a) || !w.is_gpr(condition.b)) {
      unsupported("integer compare of registers that aren't GPRs");
    }
    bool s = condition.is_signed;
    const char* op = nullptr;
    switch (condition.kind) {
      case ConditionKind::EQUAL:
        op = "eq";
        break;
      case ConditionKind::NOT_EQUAL:
        op = "ne";
        break;
      case ConditionKind::LT:
        op = s ? "slt" : "ult";
        break;
      case ConditionKind::LEQ:
        op = s ? "sle" : "ule";
        break;
      case ConditionKind::GT:
        op = s ? "sgt" : "ugt";
        break;
      case ConditionKind::GEQ:
        op = s ? "sge" : "uge";
        break;
      default:
        unsupported("invalid condition");
    }
    auto a = w.read(condition.a);
    auto b = w.read(condition.b);
    cond = w.emit(fmt::format("icmp {} {} {}, {}", op, w.gpr(), a, b));
  }
  w.branch(cond, w.label(label.idx));
}

void IR_IntegerMath::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("integer math on a register that isn't a GPR");
  }
  auto g = w.gpr();
  int mask = w.gpr() == "i32" ? 31 : 63;
  auto d = w.read(m_dest);
  auto arg = [&]() {
    if (!w.is_gpr(m_arg)) {
      unsupported("integer math with an argument that isn't a GPR");
    }
    return w.read(m_arg);
  };
  auto bin = [&](const char* op) { return w.emit(fmt::format("{} {} {}, {}", op, g, d, arg())); };
  auto shift_var = [&](const char* op) {
    auto n = w.emit(fmt::format("and {} {}, {}", g, arg(), mask));
    return w.emit(fmt::format("{} {} {}, {}", op, g, d, n));
  };
  auto i32_of = [&](const std::string& v) { return w.from_gpr(v, "i32"); };
  auto div32 = [&](const char* fn) {
    auto a = i32_of(d);
    auto b = i32_of(arg());
    auto r = w.emit(fmt::format("call i32 @{}(i32 {}, i32 {})", fn, a, b));
    // goalc sign-extends 32-bit results, unsigned division's too (as PCSX2)
    return w.to_gpr(r, "i32", true);
  };
  std::string r;
  switch (m_kind) {
    case IntegerMathKind::ADD_64:
      r = bin("add");
      break;
    case IntegerMathKind::SUB_64:
      r = bin("sub");
      break;
    case IntegerMathKind::AND_64:
      r = bin("and");
      break;
    case IntegerMathKind::OR_64:
      r = bin("or");
      break;
    case IntegerMathKind::XOR_64:
      r = bin("xor");
      break;
    case IntegerMathKind::NOT_64:
      r = w.emit(fmt::format("xor {} {}, -1", g, d));
      break;
    case IntegerMathKind::SHL_64:
      r = w.emit(fmt::format("shl {} {}, {}", g, d, m_shift_amount & mask));
      break;
    case IntegerMathKind::SHR_64:
      r = w.emit(fmt::format("lshr {} {}, {}", g, d, m_shift_amount & mask));
      break;
    case IntegerMathKind::SAR_64:
      r = w.emit(fmt::format("ashr {} {}, {}", g, d, m_shift_amount & mask));
      break;
    // x86 masks the shift count to 6 bits; LLVM's over-wide shifts are poison
    case IntegerMathKind::SHLV_64:
      r = shift_var("shl");
      break;
    case IntegerMathKind::SHRV_64:
      r = shift_var("lshr");
      break;
    case IntegerMathKind::SARV_64:
      r = shift_var("ashr");
      break;
    case IntegerMathKind::IMUL_32: {
      auto m = w.emit(fmt::format("mul i32 {}, {}", i32_of(d), i32_of(arg())));
      r = w.to_gpr(m, "i32", true);
    } break;
    case IntegerMathKind::IMUL_64:
      r = bin("mul");
      break;
    case IntegerMathKind::IDIV_32:
      r = div32("g2c_idiv32");
      break;
    case IntegerMathKind::IMOD_32:
      r = div32("g2c_imod32");
      break;
    case IntegerMathKind::UDIV_32:
      r = div32("g2c_udiv32");
      break;
    case IntegerMathKind::UMOD_32:
      r = div32("g2c_umod32");
      break;
    default:
      unsupported("unknown integer operation");
  }
  w.write(m_dest, r);
}

void IR_FloatMath::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_float(m_dest) || !w.is_float(m_arg)) {
    unsupported("float math on registers that aren't floats");
  }
  std::string r;
  auto bin = [&](const char* op) {
    auto d = w.read(m_dest);
    auto a = w.read(m_arg);
    return w.emit(fmt::format("{} float {}, {}", op, d, a));
  };
  auto fn = [&](const char* name) {
    auto d = w.read(m_dest);
    auto a = w.read(m_arg);
    return w.emit(fmt::format("call float @{}(float {}, float {})", name, d, a));
  };
  switch (m_kind) {
    case FloatMathKind::ADD_SS:
      r = bin("fadd");
      break;
    case FloatMathKind::SUB_SS:
      r = bin("fsub");
      break;
    case FloatMathKind::MUL_SS:
      r = bin("fmul");
      break;
    case FloatMathKind::DIV_SS:
      r = bin("fdiv");
      break;
    case FloatMathKind::MIN_SS:
      r = fn("g2c_fmin");
      break;
    case FloatMathKind::MAX_SS:
      r = fn("g2c_fmax");
      break;
    case FloatMathKind::SQRT_SS:
      r = w.emit(fmt::format("call float @llvm.sqrt.f32(float {})", w.read(m_arg)));
      break;
    default:
      unsupported("unknown float operation");
  }
  w.write(m_dest, r);
}

void IR_FloatToInt::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest) || !w.is_float(m_src)) {
    unsupported("float->int with unexpected classes");
  }
  auto r = w.emit(fmt::format("call i32 @g2c_f2i(float {})", w.read(m_src)));
  w.write(m_dest, w.to_gpr(r, "i32", true));
}

void IR_IntToFloat::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_float(m_dest) || !w.is_gpr(m_src)) {
    unsupported("int->float with unexpected classes");
  }
  // cvtsi2ss from 32 bits
  auto lo = w.from_gpr(w.read(m_src), "i32");
  w.write(m_dest, w.emit(fmt::format("sitofp i32 {} to float", lo)));
}

void IR_StaticVarLoad::do_codegen_llvm(LLFunctionWriter& w) {
  if (w.is_q(m_dest)) {
    auto p = w.mem_ptr(w.static_addr(m_src));
    w.write(m_dest, w.emit(fmt::format("load {}, ptr {}, align 1", w.type(m_dest), p)));
    return;
  }
  auto* sf = dynamic_cast<const StaticFloat*>(m_src);
  if (!sf || !w.is_float(m_dest)) {
    unsupported("static load that isn't a float");
  }
  u32 bits;
  memcpy(&bits, &sf->value, 4);
  w.write(m_dest, w.emit(fmt::format("bitcast i32 {} to float ; {}", (s32)bits, sf->value)));
}

void IR_LoadConstOffset::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_base)) {
    unsupported("load from a base that isn't a GPR");
  }
  auto addr = w.emit(fmt::format("add {} {}, {}", w.gpr(), w.read(m_base), m_offset));
  if (w.is_gpr(m_dest)) {
    std::string t;
    switch (m_info.size) {
      case 1:
        t = "i8";
        break;
      case 2:
        t = "i16";
        break;
      case 4:
        t = "i32";
        break;
      case 8:
        t = "i64";
        break;
      default:
        unsupported("load of an unsupported size");
    }
    auto v = w.emit(fmt::format("load {}, ptr {}, align 1", t, w.mem_ptr(addr)));
    w.write(m_dest, w.to_gpr(v, t, m_info.size < 8 && m_info.sign_extend));
  } else if (w.is_float(m_dest) && m_info.size == 4 && !m_info.sign_extend &&
             m_info.reg == RegClass::FLOAT) {
    w.write(m_dest, w.emit(fmt::format("load float, ptr {}, align 1", w.mem_ptr(addr))));
  } else if (w.is_q(m_dest) && m_info.size == 16 && !m_info.sign_extend) {
    w.write(m_dest,
            w.emit(fmt::format("load {}, ptr {}, align 1", w.type(m_dest), w.mem_ptr(addr))));
  } else {
    unsupported("load to an unsupported register");
  }
}

void IR_StoreConstOffset::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_base)) {
    unsupported("store to a base that isn't a GPR");
  }
  auto v = w.read(m_value);
  auto addr = w.emit(fmt::format("add {} {}, {}", w.gpr(), w.read(m_base), m_offset));
  if (w.is_gpr(m_value)) {
    std::string t;
    switch (m_size) {
      case 1:
        t = "i8";
        break;
      case 2:
        t = "i16";
        break;
      case 4:
        t = "i32";
        break;
      case 8:
        t = "i64";
        break;
      default:
        unsupported("store of an unsupported size");
    }
    auto tv = w.from_gpr(v, t);
    w.line(fmt::format("store {} {}, ptr {}, align 1", t, tv, w.mem_ptr(addr)));
  } else if (w.is_float(m_value) && m_size == 4) {
    w.line(fmt::format("store float {}, ptr {}, align 1", v, w.mem_ptr(addr)));
  } else if (w.is_q(m_value) && m_size == 16) {
    w.line(fmt::format("store {} {}, ptr {}, align 1", w.type(m_value), v, w.mem_ptr(addr)));
  } else {
    unsupported("store from an unsupported register");
  }
}

void IR_StaticVarAddr::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("static address to a register that isn't a GPR");
  }
  w.write(m_dest, w.static_addr(m_src));
}

void IR_FunctionCall::do_codegen_llvm(LLFunctionWriter& w) {
  w.call(m_ret, m_func, std::vector<const RegVal*>(m_args.begin(), m_args.end()));
}

void IR_FunctionAddr::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("function address to a register that isn't a GPR");
  }
  w.write(m_dest, w.function_addr(m_src));
}

void IR_RegValAddr::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("variable address to a register that isn't a GPR");
  }
  w.write(m_dest, w.var_addr(m_src));
}

void IR_RegSetAsm::do_codegen_llvm(LLFunctionWriter& w) {
  ll_reg_set(w, m_dst, m_src);
}

void IR_AsmAdd::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dst) || !w.is_gpr(m_src)) {
    unsupported(".add on a register that isn't a GPR");
  }
  auto src = w.read(m_src);
  auto dst = w.read(m_dst);
  w.write(m_dst, w.emit(fmt::format("add {} {}, {}", w.gpr(), dst, src)));
}

void IR_AsmSub::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dst) || !w.is_gpr(m_src)) {
    unsupported(".sub on a register that isn't a GPR");
  }
  auto src = w.read(m_src);
  auto dst = w.read(m_dst);
  w.write(m_dst, w.emit(fmt::format("sub {} {}, {}", w.gpr(), dst, src)));
}

void IR_JumpReg::do_codegen_llvm(LLFunctionWriter& w) {
  w.jump_reg(m_src);
}

void IR_AsmBreak::do_codegen_llvm(LLFunctionWriter& w) {
  // a breakpoint, as goalc's code, in desktop mixed mode; the all-native runtime has no debugger
  // to stop in, and logs it (the C's g2c_break)
  w.line(w.mixed() ? "call void @llvm.debugtrap()" : "call void @g2c_rt_break()");
}

void IR_AsmFNop::do_codegen_llvm(LLFunctionWriter& w) {
  (void)w;
}

void IR_AsmFWait::do_codegen_llvm(LLFunctionWriter& w) {
  (void)w;
}

void IR_GetSymbolValueAsm::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("symbol value (asm) to a register that isn't a GPR");
  }
  auto sym = w.symbol_value_addr(m_sym_name);
  auto v = w.emit(fmt::format("load i32, ptr {}, align 1", w.mem_ptr(w.to_gpr(sym, "i32", false))));
  w.write(m_dest, w.to_gpr(v, "i32", m_sext));
}

void IR_VFMath3Asm::do_codegen_llvm(LLFunctionWriter& w) {
  auto a = w.read_q(m_src1, kQ);
  auto b = w.read_q(m_src2, kQ);
  std::string r;
  switch (m_kind) {
    case Kind::XOR: {
      auto ai = w.qcast(a, kQ, "<4 x i32>");
      auto bi = w.qcast(b, kQ, "<4 x i32>");
      r = w.qcast(w.emit(fmt::format("xor <4 x i32> {}, {}", ai, bi)), "<4 x i32>", kQ);
    } break;
    case Kind::SUB:
      r = w.emit(fmt::format("fsub <4 x float> {}, {}", a, b));
      break;
    case Kind::ADD:
      r = w.emit(fmt::format("fadd <4 x float> {}, {}", a, b));
      break;
    case Kind::MUL:
      r = w.emit(fmt::format("fmul <4 x float> {}, {}", a, b));
      break;
    case Kind::DIV:
      r = w.emit(fmt::format("fdiv <4 x float> {}, {}", a, b));
      break;
    case Kind::MAX:
      r = w.emit(fmt::format("call <4 x float> @g2c_qfmax(<4 x float> {}, <4 x float> {})", a, b));
      break;
    case Kind::MIN:
      r = w.emit(fmt::format("call <4 x float> @g2c_qfmin(<4 x float> {}, <4 x float> {})", a, b));
      break;
    default:
      unsupported("unknown vf operation");
  }
  w.write_q(m_dst, r, kQ);
}

void IR_VFMath2Asm::do_codegen_llvm(LLFunctionWriter& w) {
  if (m_kind == Kind::ITOF) {
    auto a = w.read_q(m_src, "<4 x i32>");
    w.write_q(m_dst, w.emit(fmt::format("sitofp <4 x i32> {} to <4 x float>", a)), kQ);
  } else {
    auto a = w.read_q(m_src, kQ);
    w.write_q(m_dst, w.emit(fmt::format("call <4 x i32> @g2c_qf2i(<4 x float> {})", a)),
              "<4 x i32>");
  }
}

void IR_BlendVF::do_codegen_llvm(LLFunctionWriter& w) {
  // vblendps: lane i from src2 if bit i of the mask is set
  auto a = w.read_q(m_src1, "<4 x i32>");
  auto b = w.read_q(m_src2, "<4 x i32>");
  std::vector<int> idx;
  for (int i = 0; i < 4; i++) {
    idx.push_back(((m_mask >> i) & 1) ? 4 + i : i);
  }
  auto r = w.emit(fmt::format("shufflevector <4 x i32> {}, <4 x i32> {}, <4 x i32> {}", a, b,
                              shuffle_mask(idx)));
  w.write_q(m_dst, r, "<4 x i32>");
}

namespace {
void ll_swizzle(LLFunctionWriter& w, const RegVal* dst, const RegVal* src, unsigned ctrl) {
  auto a = w.read_q(src, "<4 x i32>");
  std::vector<int> idx;
  for (int i = 0; i < 4; i++) {
    idx.push_back((ctrl >> (2 * i)) & 3);
  }
  auto r = w.emit(fmt::format("shufflevector <4 x i32> {}, <4 x i32> poison, <4 x i32> {}", a,
                              shuffle_mask(idx)));
  w.write_q(dst, r, "<4 x i32>");
}
}  // namespace

void IR_SplatVF::do_codegen_llvm(LLFunctionWriter& w) {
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
  ll_swizzle(w, m_dst, m_src, ctrl);
}

void IR_SwizzleVF::do_codegen_llvm(LLFunctionWriter& w) {
  ll_swizzle(w, m_dst, m_src, m_controlBytes);
}

void IR_SqrtVF::do_codegen_llvm(LLFunctionWriter& w) {
  auto a = w.read_q(m_src, kQ);
  w.write_q(m_dst, w.emit(fmt::format("call <4 x float> @llvm.sqrt.v4f32(<4 x float> {})", a)), kQ);
}

void IR_Int128Math3Asm::do_codegen_llvm(LLFunctionWriter& w) {
  // rd = op(rs = src1, rt = src2), as the PS2's MMI (see goal2c_rt.h)
  auto shuf = [&](const std::string& t, int n, bool b_first, const std::vector<int>& idx) {
    auto a = w.read_q(m_src1, t);
    auto b = w.read_q(m_src2, t);
    auto r = w.emit(fmt::format("shufflevector {} {}, {} {}, <{} x i32> {}", t, b_first ? b : a, t,
                                b_first ? a : b, n, shuffle_mask(idx)));
    w.write_q(m_dst, r, t);
  };
  // interleave the low or high halves: r[2i] = b[i + base], r[2i + 1] = a[i + base]
  auto ext = [&](const std::string& t, int n, bool upper) {
    std::vector<int> idx;
    int base = upper ? n / 2 : 0;
    for (int i = 0; i < n / 2; i++) {
      idx.push_back(base + i);
      idx.push_back(n + base + i);
    }
    shuf(t, n, true, idx);
  };
  auto lanes = [&](const std::string& t, const char* op) {
    auto a = w.read_q(m_src1, t);
    auto b = w.read_q(m_src2, t);
    w.write_q(m_dst, w.emit(fmt::format("{} {} {}, {}", op, t, a, b)), t);
  };
  auto cmp = [&](const std::string& t, const std::string& bt, const char* op) {
    auto a = w.read_q(m_src1, t);
    auto b = w.read_q(m_src2, t);
    auto c = w.emit(fmt::format("icmp {} {} {}, {}", op, t, a, b));
    w.write_q(m_dst, w.emit(fmt::format("sext {} {} to {}", bt, c, t)), t);
  };
  switch (m_kind) {
    case Kind::PEXTLB:
      ext("<16 x i8>", 16, false);
      break;
    case Kind::PEXTUB:
      ext("<16 x i8>", 16, true);
      break;
    case Kind::PEXTLH:
      ext("<8 x i16>", 8, false);
      break;
    case Kind::PEXTUH:
      ext("<8 x i16>", 8, true);
      break;
    case Kind::PEXTLW:
      ext("<4 x i32>", 4, false);
      break;
    case Kind::PEXTUW:
      ext("<4 x i32>", 4, true);
      break;
    case Kind::PCPYLD:  // r.d0 = b.d0, r.d1 = a.d0
      shuf("<2 x i64>", 2, true, {0, 2});
      break;
    case Kind::PCPYUD:  // r.d0 = a.d1, r.d1 = b.d1
      shuf("<2 x i64>", 2, false, {1, 3});
      break;
    case Kind::PSUBW:
      lanes("<4 x i32>", "sub");
      break;
    case Kind::PADDB:
      lanes("<16 x i8>", "add");
      break;
    case Kind::PCEQB:
      cmp("<16 x i8>", "<16 x i1>", "eq");
      break;
    case Kind::PCEQH:
      cmp("<8 x i16>", "<8 x i1>", "eq");
      break;
    case Kind::PCEQW:
      cmp("<4 x i32>", "<4 x i1>", "eq");
      break;
    case Kind::PCGTB:
      cmp("<16 x i8>", "<16 x i1>", "sgt");
      break;
    case Kind::PCGTH:
      cmp("<8 x i16>", "<8 x i1>", "sgt");
      break;
    case Kind::PCGTW:
      cmp("<4 x i32>", "<4 x i1>", "sgt");
      break;
    case Kind::POR:
      lanes(kI128, "or");
      break;
    case Kind::PXOR:
      lanes(kI128, "xor");
      break;
    case Kind::PAND:
      lanes(kI128, "and");
      break;
    case Kind::PACKUSWB: {
      // vpackuswb a, b: the 8 halfwords of a then of b, saturated to unsigned bytes
      auto a = w.read_q(m_src1, "<8 x i16>");
      auto b = w.read_q(m_src2, "<8 x i16>");
      std::vector<int> idx;
      for (int i = 0; i < 16; i++) {
        idx.push_back(i);
      }
      auto cat = w.emit(fmt::format("shufflevector <8 x i16> {}, <8 x i16> {}, <16 x i32> {}", a, b,
                                    shuffle_mask(idx)));
      auto lo =
          w.emit(fmt::format("call <16 x i16> @llvm.smax.v16i16(<16 x i16> {}, <16 x i16> "
                             "zeroinitializer)",
                             cat));
      auto hi =
          w.emit(fmt::format("call <16 x i16> @llvm.smin.v16i16(<16 x i16> {}, <16 x i16> {})", lo,
                             splat("i16", 16, "255")));
      w.write_q(m_dst, w.emit(fmt::format("trunc <16 x i16> {} to <16 x i8>", hi)), "<16 x i8>");
    } break;
    default:
      unsupported("unknown int128 operation");
  }
}

void IR_Int128Math2Asm::do_codegen_llvm(LLFunctionWriter& w) {
  if (!m_imm.has_value()) {
    unsupported("int128 without an immediate");
  }
  unsigned n = (unsigned)*m_imm;
  auto elem = [](const std::string& t) {
    auto x = t.find("x ");
    return t.substr(x + 2, t.size() - x - 3);  // "<4 x i32>" -> "i32"
  };
  // count out of range: zero (logical shifts) or the sign (arithmetic), as x86's vpsrld & co.
  auto lanes_shift = [&](const std::string& t, int lanes, unsigned bits, const char* op, bool sra) {
    if (!sra && n > bits - 1) {
      w.write_q(m_dst, "zeroinitializer", t);
      return;
    }
    unsigned c = sra ? std::min(n, bits - 1) : n;
    auto a = w.read_q(m_src, t);
    auto r =
        w.emit(fmt::format("{} {} {}, {}", op, t, a, splat(elem(t), lanes, std::to_string(c))));
    w.write_q(m_dst, r, t);
  };
  auto shuffle16 = [&](bool high) {
    auto a = w.read_q(m_src, "<8 x i16>");
    std::vector<int> idx;
    for (int i = 0; i < 8; i++) {
      idx.push_back(i);
    }
    for (int i = 0; i < 4; i++) {
      int sel = (n >> (2 * i)) & 3;
      idx[(high ? 4 : 0) + i] = (high ? 4 : 0) + sel;
    }
    auto r = w.emit(fmt::format("shufflevector <8 x i16> {}, <8 x i16> poison, <8 x i32> {}", a,
                                shuffle_mask(idx)));
    w.write_q(m_dst, r, "<8 x i16>");
  };
  auto byte_shift = [&](const char* op) {
    auto a = w.read_q(m_src, kI128);
    if (n >= 16) {
      w.write_q(m_dst, "0", kI128);
      return;
    }
    w.write_q(m_dst, w.emit(fmt::format("{} i128 {}, {}", op, a, n * 8)), kI128);
  };
  switch (m_kind) {
    case Kind::PW_SLL:
      lanes_shift("<4 x i32>", 4, 32, "shl", false);
      break;
    case Kind::PW_SRL:
      lanes_shift("<4 x i32>", 4, 32, "lshr", false);
      break;
    case Kind::PW_SRA:
      lanes_shift("<4 x i32>", 4, 32, "ashr", true);
      break;
    case Kind::PH_SLL:
      lanes_shift("<8 x i16>", 8, 16, "shl", false);
      break;
    case Kind::PH_SRL:
      lanes_shift("<8 x i16>", 8, 16, "lshr", false);
      break;
    case Kind::VPSRLDQ:  // bytes down
      byte_shift("lshr");
      break;
    case Kind::VPSLLDQ:  // bytes up
      byte_shift("shl");
      break;
    case Kind::VPSHUFLW:
      shuffle16(false);
      break;
    case Kind::VPSHUFHW:
      shuffle16(true);
      break;
    default:
      unsupported("unknown int128 operation");
  }
}

void IR_GetStackAddr::do_codegen_llvm(LLFunctionWriter& w) {
  if (!w.is_gpr(m_dest)) {
    unsupported("stack address to a register that isn't a GPR");
  }
  w.write(m_dest, w.stack_addr(m_slot));
}
