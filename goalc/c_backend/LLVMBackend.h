/*!
 * @file LLVMBackend.h
 * goal2ll: goalc's IR to textual LLVM IR, beside goal2c (CBackend.h), for phase 0's comparison
 * of the two routes on the Vita (docs/vita/ROADMAP.md).
 *
 * It walks the same IR as goal2c, before register allocation, and keeps goal2c's runtime ABI
 * (goalc/c_backend/runtime/goal2c_rt.h): the same tables (g2c_<obj>_funcs, g2c_<obj>_info,
 * g2c_<obj>_link), the same symbol/static/function-object lookups and the same values in every
 * register. Each function's IR follows its C translation instruction by instruction, so the two
 * can be compared bit for bit:
 *
 * - GPRs are i64 (or i32 in the measurement-only 32-bit variant, like G2C_GPR32). LLVM's integer
 *   math wraps, and every widening is an explicit sext or zext.
 * - VECTOR_FLOAT registers are <4 x float> and INT_128 registers are i128; moves between them are
 *   bitcasts. 128-bit arguments and returns are <4 x float> (NEON q registers on ARMv7).
 * - Division calls a helper with goalc's result for a zero divisor; shift counts are masked;
 *   float to int saturates or not as goalc's backend does.
 * - Edge cases follow the backend that compiled the IR (goalc's arm64 backend: G2C_SEM_ARM64 in
 *   the C), since the IR has no preprocessor.
 *
 * The IR has no target triple or data layout: clang supplies them (-Wno-override-module), so the
 * same file builds for the desktop and for ARMv7.
 *
 * From GOAL: (asm-file "goal_src/.../math.gc" :goal2ll "out/goal2c/jak1/math.ll") writes
 *   math.ll        native calls (the Vita, and the harness)
 *   math-mixed.ll  calls through g2c_host_call (desktop mixed mode, G2C_PC_MIXED in the C)
 *   math-gpr32.ll  32-bit GPRs, only to measure their cost (not equivalent, like G2C_GPR32)
 *
 * The native file (math.ll) is also what the all-native runtime (the Vita) builds, so it has
 * what the C has outside G2C_PC_MIXED: the file's top level (G2C_FN_TOP_LEVEL), a table entry
 * without a function for each function it can't translate (G2C_FN_UNTRANSLATED), and (break) as
 * a call to g2c_rt_break (the C's G2C_NATIVE_PP). With GOAL2C_LL_VITA=1, goalc writes only that
 * file, with each call checking its native pointer (the C's G2C_NATIVE_CHECK).
 */
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "CBackend.h"

#include "common/type_system/TypeSpec.h"

class TypeSystem;

namespace goal2c {

struct LLOptions {
  //! Desktop mixed mode: calls go through the runtime (g2c_host_call), as with G2C_PC_MIXED.
  bool mixed = false;
  //! 64, or 32 to measure 32-bit GPRs (not equivalent, like G2C_GPR32).
  int gpr_bits = 64;
  //! The all-native runtime's check of each call's native pointer (G2C_NATIVE_CHECK in the C):
  //! a function object without native code calls g2c_rt_bad_call's function instead. Symbols
  //! that only debug-segment functions use are linked with g2c_rt_symbol_debug then too.
  bool native_check = false;
  //! Where a symbol's value is from its address (CFunctionWriter::FileState::sym_value_offset).
  int sym_value_offset = 0;
  //! Narrowing (LLVMNarrow.h): GPRs kept in 32 bits where that's exact.
  bool narrow = false;
  //! With narrow: also registers of pointer-like GOAL types (structures, basics, symbols,
  //! pointers), assumed to hold GOAL addresses (below 2^32, read zero-extended). Needs types.
  bool narrow_types = false;
  //! With narrow_types: (pointer x) and (inline-array x) registers too, not only structures.
  bool narrow_types_pointers = false;
  //! The target's pointers are 32 bits (the Vita's native files): a GOAL address wraps at 32
  //! bits, so it needs only its low 32 bits. Not on a 64-bit desktop, where goal2c's stack
  //! addresses (C stack - GOAL memory) need all 64.
  bool ptr32 = false;
  //! The typed calling convention, in native files (not mixed): a function whose GOAL type has
  //! pointer-like or float arguments, or such a return, also gets an entry that takes and returns
  //! those as i32 (typed_signature). The function object keeps the 64-bit entry in its first word
  //! (for the runtime and any caller), and the runtime puts the typed entry in its second word and
  //! the signature's code in its third (words of a pointer's size). A caller that knows the
  //! callee's GOAL type calls the typed entry when the codes match, or else an adapter to the
  //! 64-bit entry. Needs types.
  bool typed_calls = false;
  //! With typed_calls: each typed call with pointer-like arguments tells the runtime
  //! (g2c_rt_wide_arg) when one of them has a nonzero upper half and the callee's typed entry
  //! isn't the expected one, so the adapter drops that half (GOAL2C_CHECK_WIDE=1).
  bool check_wide = false;
  //! goalc's type system, for narrow_types and typed_calls.
  const TypeSystem* types = nullptr;
};

//! The typed calling convention's class of a GOAL type: 'p' pointer-like (i32, zero-extended),
//! 'f' float (i32, sign-extended, as goalc moves floats to GPRs), 'n' none (returns only: i32,
//! nothing to keep), 'w' anything else (i64). method_type replaces _type_ ("#f" for none).
char typed_class(const TypeSystem* ts,
                 const TypeSpec& t,
                 bool is_return,
                 const std::string& method_type = "#f");
//! The signature of a function type for the typed convention: one class per argument, ':', the
//! return's class ("pw:p"); "" if the type has no argument list or is varargs. (Calls and
//! functions with 128-bit arguments or returns don't use the typed convention.)
std::string typed_signature(const TypeSystem* ts,
                            const TypeSpec& fn_type,
                            const std::string& method_type = "#f");
//! Does the signature differ from the 64-bit convention ('w' everywhere)?
bool typed_signature_useful(const std::string& sig);
//! The signature's code in function objects (never 0).
u32 typed_signature_code(const std::string& sig);

/*!
 * Collects the LLVM IR of one function while walking its IR. Each IR::do_codegen_llvm writes
 * its instructions here. Each virtual register is an alloca (promoted to SSA by clang's mem2reg),
 * zeroed at entry like goal2c's C locals.
 */
class LLFunctionWriter {
 public:
  using FileState = CFunctionWriter::FileState;
  LLFunctionWriter(const FunctionEnv* env, FileState* file, const LLOptions& opt);

  //! The GPR type: "i64" (or "i32").
  std::string gpr() const;
  bool is_gpr(const RegVal* rv) const;
  bool is_float(const RegVal* rv) const;
  bool is_q(const RegVal* rv) const;
  bool is_pp(const RegVal* rv) const;
  //! LLVM type of a register: gpr(), "float", "<4 x float>" or "i128".
  std::string type(const RegVal* rv) const;
  //! Do the C and this IR follow goalc's arm64 backend's edge cases?
  bool sem_arm64() const;
  bool mixed() const { return m_opt.mixed; }

  //! Emits "%tN = <rhs>" and returns "%tN".
  std::string emit(const std::string& rhs);
  //! Adds a line (an instruction without a result).
  void line(const std::string& text);
  //! The register's value, of type(rv).
  std::string read(const RegVal* rv);
  //! Sets the register to value, which has type(rv).
  void write(const RegVal* rv, const std::string& value);
  //! Converts an integer of type from to the GPR type (sext or zext if narrower).
  std::string to_gpr(const std::string& v, const std::string& from, bool sign);
  //! Converts a GPR value to integer type to (trunc, or zext if wider).
  std::string from_gpr(const std::string& v, const std::string& to);
  //! Reinterprets a 128-bit value between "<4 x float>", "i128", "<4 x i32>" and so on.
  std::string qcast(const std::string& v, const std::string& from, const std::string& to);
  //! A 128-bit register as another 128-bit type.
  std::string read_q(const RegVal* rv, const std::string& as);
  void write_q(const RegVal* rv, const std::string& v, const std::string& from);
  //! A GPR constant.
  std::string gpr_const(u64 v) const;
  //! Host pointer of a GOAL address held in a GPR value.
  std::string mem_ptr(const std::string& goal_addr);
  //! The GOAL address of a symbol (i32).
  std::string symbol(const std::string& name);
  //! GOAL address of a symbol's value, as an i32 value (symbol() plus sym_value_offset).
  std::string symbol_value_addr(const std::string& name);
  //! The GOAL address of a static object, as a GPR value.
  std::string static_addr(const StaticObject* obj);
  //! The GOAL address of a function object of this file, as a GPR value.
  std::string function_addr(const FunctionEnv* fe);
  //! The GOAL address of stack slot `slot` (GOAL 'stack variables), as a GPR value.
  std::string stack_addr(int slot);
  //! The GOAL address of a register forced on the stack ((& var)), as a GPR value.
  std::string var_addr(const RegVal* rv);
  //! The label of IR instruction ir_idx (and marks it as a jump target).
  std::string label(int ir_idx);
  void jump(const std::string& target);
  void branch(const std::string& cond, const std::string& target);
  //! Function call: f is a GPR value with the function object's GOAL address.
  void call(const RegVal* ret, const RegVal* f, const std::vector<const RegVal*>& args);
  //! Throws if there are constraints to special registers the IR can't represent.
  void check_constraints() const;
  void begin_ir(int ir_idx);

  int current_ir = 0;
  const RegVal* return_reg = nullptr;
  std::vector<const RegVal*> params;

  std::string finish(const std::string& name);
  //! As the C's (CFunctionWriter::track_return_reg): a function without a return value returns
  //! what goalc leaves in the return register, kept in %x0.
  void track_return_reg(int ireg_id);
  bool tracks_return_reg = false;
  std::vector<bool> param_is_q;
  bool ret_is_q = false;
  bool has_q_signature() const;
  bool writes_pp() const { return m_writes_pp; }

  //! The typed convention's signature of this function ("" for none): its body is then
  //! <name>__t with i32 for the 'p', 'f' and 'n' classes, and <name> converts from i64.
  std::string typed_sig;

  //! The kernel's non-local jumps, as in CFunctionWriter::mark_written: writes to sp and lr go
  //! to %jr_sp / %jr_ra, and a .jr becomes a call to g2c_rt_jr.
  void jump_reg(const RegVal* target);
  bool kernel_jump() const { return m_kernel_jump; }

 private:
  enum class Special { NONE, PP, SP, OFF, ST, EXEC, LR };
  Special special(const RegVal* rv) const;
  std::string var(const RegVal* rv);
  std::string entry_alloca(const std::string& name, const std::string& type, int align);
  std::string read_special_local(const std::string& name);

  const FunctionEnv* m_env;
  FileState* m_file;
  LLOptions m_opt;
  int m_tmp = 0;
  int m_blocks = 0;
  bool m_writes_pp = false;
  bool m_kernel_jump = false;
  bool m_sp_written = false;
  bool m_lr_written = false;
  int m_stack_bytes = 0;
  std::map<int, std::string> m_vars;  // ireg id -> LLVM type
  std::map<int, bool> m_var_ptr;      // ireg id -> every GOAL type is pointer-like
  std::map<int, const IRegConstraint*> m_everywhere;
  std::set<int> m_label_targets;
  std::vector<std::string> m_entry;  // allocas, in the entry block
  std::set<std::string> m_entry_names;
  std::vector<std::pair<int, std::string>> m_body;

  //! A typed call, whose classes finish decides: a 'p' argument is 'w' where its value isn't
  //! proven to be a zero-extended 32-bit one (a handle passed as a pointer keeps its pid).
  struct TypedCall {
    std::string sig;               // the classes the callee's GOAL type gives
    std::string use;               // the classes used
    std::string fv, fo, code, tp;  // function object (GPR, pointer), its code, its typed entry
    std::vector<std::string> vals;
  };
  std::vector<TypedCall> m_typed_calls;
  std::vector<std::string> expand_typed_call(int k) const;
};

struct LLFileResult {
  std::string ir;
  std::vector<std::string> translated;
  std::vector<std::string> skipped;
  std::string top_level_skipped;  // why the top level wasn't translated ("" = it was, or mixed)
  //! Narrowing: GPR registers looked at, narrowed by value, by use and by GOAL type.
  int narrow_stats[4] = {0, 0, 0, 0};
  //! Typed convention: functions with a typed entry, signatures of typed calls.
  int typed_functions = 0;
  int typed_call_sigs = 0;
  //! Pointer-like arguments kept in 64 bits because the body looks at their upper half.
  int wide_pointer_args = 0;
  //! Typed calls' pointer-like arguments kept in 64 bits: not proven zero-extended.
  int wide_call_args = 0;
};

//! Translates every function of a FileEnv to an LLVM IR module (the top level too, except in
//! mixed mode), with the same arguments as emit_file.
LLFileResult emit_file_llvm(FileEnv* env,
                            const std::string& obj_name,
                            const StaticLocations& statics,
                            const FunctionLocations& functions,
                            const std::vector<u8>& object_data,
                            emitter::InstructionSet isa,
                            const LLOptions& opt);

}  // namespace goal2c
