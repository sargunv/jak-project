/*!
 * @file CBackend.h
 * goal2c: an ahead-of-time backend that translates goalc's IR to C.
 *
 * From jak-vita (https://github.com/Diegoio68/jak-vita, branch fase1-goal2c, ISC license like
 * OpenGOAL), by Diego and contributors. Ported to this fork with arm64 support: the C is checked
 * against whichever backend (x86 or arm64) compiled the game's objects. Comments in
 * CBackend.cpp are partly still in Spanish, as in jak-vita.
 *
 * It runs after the front end (compile_object_file) and BEFORE register allocation: each virtual
 * register of the IR (IRegister) becomes a C local variable, and jumps to labels become goto. The
 * C compiler allocates registers.
 *
 * From GOAL: (asm-file "goal_src/.../math.gc" :goal2c "out/goal2c/math.c")
 *
 * LLVMBackend.h is a second emitter (textual LLVM IR) that shares FileState, the locations and
 * the runtime ABI (runtime/goal2c_rt.h), with its own IR::do_codegen_llvm hook.
 */
#pragma once

#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "common/common_types.h"

#include "goalc/emitter/InstructionSet.h"

class FileEnv;
class FunctionEnv;
class RegVal;
class StaticObject;
struct Label;
struct IRegConstraint;

namespace goal2c {

/*!
 * Collects the C of one function while walking its IR. Each IR::do_codegen_c writes its lines
 * here; the writer tracks variables, labels and symbols used.
 */
class CFunctionWriter {
 public:
  //! State shared by every function of a file.
  struct FileState {
    std::map<std::string, int> symbols;               // name -> index in g2c_sym
    std::map<const StaticObject*, int> static_idx;    // static object -> index in the file
    std::set<int> used_statics;                       // statics the C refers to
    std::map<const FunctionEnv*, int> func_addr_idx;  // function (mov-fa) -> index in g2c_fn
    //! Is the function being translated in the debug segment? Symbols that only those functions
    //! use are interned by goalc's linker only when that segment is loaded (with -debug), so the
    //! all-native runtime's link mustn't intern them either (g2c_rt_symbol_debug).
    bool in_debug_segment = false;
    std::set<std::string> loaded_symbols;  // symbols used outside the debug segment
    //! The backend that compiled the IR: its register constraints name its registers.
    emitter::InstructionSet isa = emitter::InstructionSet::X86;
    //! Where a symbol's value is, from the symbol's address: 0 in Jak 1, -1 from Jak 2 on (a
    //! symbol's address is odd there and its value is the word before it; see klink's
    //! LINK_SYM_NO_OFFSET_FLAG).
    int sym_value_offset = 0;
    //! goal2ll's narrowing (LLVMNarrow.h): GPR registers looked at, narrowed by value, by use
    //! and by GOAL type.
    int narrow_stats[4] = {0, 0, 0, 0};
    //! goal2ll's typed calling convention: the signatures ("pw:p") of this file's typed calls,
    //! each needing an adapter to the 64-bit convention.
    std::set<std::string> typed_sigs;
    //! Pointer-like arguments kept in 64 bits because the body looks at their upper half.
    int wide_pointer_args = 0;
    //! Typed calls' pointer-like arguments kept in 64 bits: not proven zero-extended.
    int wide_call_args = 0;
  };

  CFunctionWriter(const FunctionEnv* env, FileState* file);

  //! Name of the C variable of a virtual register (and declares it).
  std::string var(const RegVal* rv);
  //! C type of a virtual register ("g2c_gpr", "float" or "g2c_q"); throws if unsupported.
  std::string ctype(const RegVal* rv) const;
  bool is_gpr(const RegVal* rv) const;
  //! Is the variable the pp register (the current process, self in behaviors)?
  bool is_pp(const RegVal* rv) const;
  bool is_float(const RegVal* rv) const;
  //! 128-bit register (VECTOR_FLOAT or INT_128): type g2c_q.
  bool is_q(const RegVal* rv) const;
  static std::string var_prefix(const std::string& ctype);
  //! C label for an IR instruction index (and marks it as a jump target).
  std::string label(int ir_idx);
  //! Index of the symbol in the file's table: g2c_sym[i] is its GOAL address.
  std::string symbol(const std::string& name);
  //! GOAL address of a symbol's value (symbol() plus the game's sym_value_offset).
  std::string symbol_value_addr(const std::string& name);
  //! GOAL address of a static object of the file (string, structure...).
  std::string static_addr(const StaticObject* obj);
  //! GOAL address of the function object of a function of the file (lambdas: mov-fa).
  std::string function_addr(const FunctionEnv* fe);
  //! Does the function write pp (suspend, with-proc...)? See finish().
  bool writes_pp() const;
  //! Throws if there are constraints to special registers the C can't represent.
  void check_constraints() const;
  //! Starts translating IR instruction ir_idx.
  void begin_ir(int ir_idx);
  //! Adds a line of C to the body.
  void line(const std::string& text);
  //! Copies src to dest, converting between classes (GPR <-> float) as goalc does.
  void reg_set(const RegVal* dest, const RegVal* src);

  //! Index of the IR instruction being translated.
  int current_ir = 0;
  //! Return register (set by IR_Return).
  const RegVal* return_reg = nullptr;
  //! Parameters, in order (set by the first IR_ValueReset).
  std::vector<const RegVal*> params;
  //! GOAL address of stack slot `slot` (GOAL 'stack variables). Reserves the area.
  std::string stack_addr(int slot);

  //! Generates the full text of the function.
  std::string finish(const std::string& c_name);

  //! A function without a return value (none) returns what goalc's code leaves in the return
  //! register (x0 or rax): callers sometimes use it (Jak 2's metalmonk-method-179 leaves the
  //! matrix quaternion->matrix returned, which enemy-method-77 reads as a vector). The C keeps
  //! it in g2c_x0: its first GPR parameter at entry, then each GPR the allocator put in that
  //! register when an instruction writes it (see return_reg_writes).
  void track_return_reg(int ireg_id);
  bool tracks_return_reg = false;

  //! Signature (after finish): which parameters are 128-bit, and whether the return is.
  std::vector<bool> param_is_q;
  bool ret_is_q = false;
  bool has_q_signature() const;

  //! The kernel's non-local jumps (deactivate's and abandon-thread's jump to return-from-thread,
  //! and enter-state's jump to the new state's code on a reset stack) write sp and lr right
  //! before a .jr. In C those writes go to the locals g2c_jr_sp / g2c_jr_ra, and the .jr becomes
  //! g2c_rt_jr(target, sp, lr, a0..a3) (goal2c_rt.h), which the runtime does. Call before
  //! var(dest) of a write: it notes when sp and lr have been written.
  void mark_written(const RegVal* rv);
  //! The C variable of GOAL argument register i if the function has one (rlet carg0..), or "0".
  std::string jr_arg(int i);
  //! sp / lr as set before a .jr, or 0 if the function didn't set them.
  std::string jr_sp() const { return m_sp_written ? "g2c_jr_sp" : "0"; }
  std::string jr_ra() const { return m_lr_written ? "g2c_jr_ra" : "0"; }
  //! The function makes such a jump (G2C_FN_KERNEL_JUMP).
  bool kernel_jump = false;

 private:
  const FunctionEnv* m_env;
  FileState* m_file;
  std::map<int, std::string> m_vars;  // ireg id -> C type
  std::set<int> m_addr_taken;         // variables whose address is taken (forced on stack)
  // ireg id -> constraint "everywhere in the function" (rlet :reg and self in behaviors). An rlet
  // that reuses an already constrained register (pp in a behavior, or the second with-pp of a
  // function) creates a new RegVal WITHOUT rlet_constraint: the constraint is only here.
  std::map<int, const IRegConstraint*> m_everywhere;
  std::set<int> m_label_targets;
  bool m_uses_stack = false;
  bool m_sp_written = false;
  bool m_lr_written = false;
  bool m_uses_jr = false;
  // body: (IR index, text)
  std::vector<std::pair<int, std::string>> m_body;
};

//! Static object -> (segment, offset in the segment) in the generated object.
using StaticLocations = std::map<const StaticObject*, std::pair<int, int>>;

//! Function object in the generated object: segment, offset (first instruction) and length.
struct FunctionLocation {
  int seg = -1;
  int offset = -1;
  int length = 0;
};
using FunctionLocations = std::map<const FunctionEnv*, FunctionLocation>;

struct FileResult {
  std::string c_source;
  std::vector<std::string> translated;  // translated functions
  std::vector<std::string> skipped;     // "name: reason"
  std::string top_level_skipped;        // why the top level wasn't translated ("" = it was)
};

//! Translates every function (not the top level) of a FileEnv to a C file.
//! statics: where goalc put each static in the object it generated for this file.
//! functions: where each function is in that object (lambdas, and patching in mixed mode).
//! object_data: that object (its segment sizes are kept as a fingerprint).
//! isa: the backend that generated it.
//! sym_value_offset: where a symbol's value is from its address (FileState::sym_value_offset).
FileResult emit_file(FileEnv* env,
                     const std::string& obj_name,
                     const StaticLocations& statics,
                     const FunctionLocations& functions,
                     const std::vector<u8>& object_data,
                     emitter::InstructionSet isa,
                     int sym_value_offset = 0);

//! The GPR virtual registers that IR instruction ir_idx of fe writes into the return register
//! (as goalc's register allocator placed them there).
std::vector<int> return_reg_writes(FunctionEnv* fe, int ir_idx, emitter::InstructionSet isa);
//! Does fe return a value (an IR_Return)?
bool has_return_value(const FunctionEnv* fe);

//! Turns a GOAL name into a valid C identifier.
std::string mangle(const std::string& goal_name);

//! The name a function has in g2c_func_entry: its GOAL name, or "(method <id> <type>)".
std::string function_goal_name(FunctionEnv* fe);

}  // namespace goal2c
