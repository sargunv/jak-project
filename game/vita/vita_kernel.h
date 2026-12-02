#pragma once

/*!
 * @file vita_kernel.h
 * The GOAL kernel on the PS Vita, where every GOAL function is native code built ahead of time.
 *
 * goal2c (goalc/c_backend) translates all of Jak 1 to C on a desktop (vita/scripts/vita-goal2c.py),
 * and the C is linked into the executable. When the runtime links an object, link_object() puts
 * each function's native pointer where its code would be (decision 1 of the plan: a function
 * object's first 4 bytes hold its C function), so a GOAL call reads the pointer and calls it.
 * The 8 asm functions of the kernel (thread switches, catch and throw) are written here, on the
 * primitives of asm_funcs_armv7.S.
 *
 * C kernel functions that GOAL calls (print, format, malloc...) go through adapters, made at
 * compile time by GOAL_C_FN (see below), which take GOAL's 64-bit arguments and convert them to
 * the C function's types, as the x86-64 and arm64 calling conventions do implicitly.
 */

#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>

#include "common/common_types.h"

struct ObjectFileHeader;

extern "C" {
//! pp, the current process (goalc's r13/x20). The generated C uses it with G2C_NATIVE_PP.
extern uint64_t g2c_pp;
}

namespace vita_kernel {

using GoalFn8 = u64 (*)(u64, u64, u64, u64, u64, u64, u64, u64);

//! A C function GOAL can call, with its adapters (see GOAL_C_FN).
struct NativeCFunction {
  u32 magic;
  GoalFn8 call;     // the arguments converted to the C function's types
  GoalFn8 call_pp;  // the same with argument 3 replaced by pp (make_function_from_c's arg3_is_pp)
  GoalFn8 call_stack;  // for f(u64* args): the 8 arguments in an array (format, link...)
};
constexpr u32 kNativeCMagic = 0x43544e56;  // "VNTC"

namespace detail {
template <typename T>
T from_gpr(u64 v) {
  if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
    return (T)v;
  } else if constexpr (std::is_pointer_v<T>) {
    // the value as it is, as on x86-64 (sceDmaSync takes the channel's PS2 address and ignores it)
    return (T)(uintptr_t)(u32)v;
  } else {
    return T((u32)v);  // Ptr<T>: a GOAL address
  }
}

template <typename R>
u64 to_gpr(R r) {
  if constexpr (std::is_same_v<R, bool>) {
    return r ? 1 : 0;
  } else if constexpr (std::is_integral_v<R> || std::is_enum_v<R>) {
    // as the x86-64 and arm64 code does: a 32-bit result is zero-extended
    if constexpr (sizeof(R) <= 4) {
      return (u64)(u32)r;
    } else {
      return (u64)r;
    }
  } else if constexpr (std::is_pointer_v<R>) {
    return (u64)(uintptr_t)r;
  } else {
    return (u64)r.offset;  // Ptr<T>
  }
}

template <auto F>
struct Adapter;

template <typename R, typename... A, R (*F)(A...)>
struct Adapter<F> {
  static_assert(sizeof...(A) <= 8, "GOAL passes at most 8 arguments");

  template <size_t... I>
  static u64 invoke(const u64* a, std::index_sequence<I...>) {
    if constexpr (std::is_void_v<R>) {
      F(from_gpr<A>(a[I])...);
      return 0;
    } else {
      return to_gpr<R>(F(from_gpr<A>(a[I])...));
    }
  }

  static u64 call(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6, u64 a7) {
    const u64 a[8] = {a0, a1, a2, a3, a4, a5, a6, a7};
    return invoke(a, std::index_sequence_for<A...>{});
  }

  static u64 call_pp(u64 a0, u64 a1, u64 a2, u64, u64 a4, u64 a5, u64 a6, u64 a7) {
    const u64 a[8] = {a0, a1, a2, g2c_pp, a4, a5, a6, a7};
    return invoke(a, std::index_sequence_for<A...>{});
  }

  //! f(u64* args) or f(void* args), registered with make_stack_arg_function_symbol_from_c
  static u64 call_stack(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6, u64 a7) {
    if constexpr (sizeof...(A) == 1 && (std::is_pointer_v<A> && ...)) {
      u64 a[8] = {a0, a1, a2, a3, a4, a5, a6, a7};
      if constexpr (std::is_void_v<R>) {
        F((A)a...);
        return 0;
      } else {
        return to_gpr<R>(F((A)a...));
      }
    } else {
      return 0;
    }
  }

  static constexpr NativeCFunction descriptor() {
    constexpr bool stack = sizeof...(A) == 1 && (std::is_pointer_v<A> && ...);
    return {kNativeCMagic, &call, &call_pp, stack ? &call_stack : nullptr};
  }
};

template <auto F>
inline constexpr NativeCFunction kDescriptor = Adapter<F>::descriptor();
}  // namespace detail

//! A NativeCFunction for F, in the place of its function pointer (see GOAL_C_FN).
template <auto F>
void* native_c_function() {
  return (void*)&detail::kDescriptor<F>;
}

//! The native function make_function_from_c and friends put in a function object: from a
//! GOAL_C_FN pointer (or nullptr and a log message for a plain C function pointer, which the
//! Vita can't call with GOAL's arguments).
void* native_for_c_function(void* goal_c_fn, bool arg3_is_pp, bool stack_args, const char* what);

//! Puts a native function in the function object at GOAL address fn.
void set_native(u32 fn, void* native);
//! The native function of the function object at GOAL address fn.
void* native_of(u32 fn);
//! Native functions for the kernel's `nothing` and zero stubs.
void* native_nothing();
void* native_zero();

//! A new runtime starts (the first kernel object links).
void reset();

//! The saved stacks of suspended threads, for the heartbeat (any thread).
std::string saved_stacks_status();
//! After an object's segments are linked, before its top level runs: puts the native code of
//! each of its functions in place (entry: the top-level function's GOAL address).
void link_object(const char* name, ObjectFileHeader* ofh, u32 entry);

//! Calls a GOAL function from C++ with pp set as given. Moves to the GOAL kernel stack (in GOAL
//! memory, where GOAL code must run: its stack variables are GOAL addresses) unless it's already
//! running on a stack in GOAL memory.
u64 call_goal(u32 fn, u64 a, u64 b, u64 c, u64 pp);
//! Calls a GOAL function on the given stack (host address of its top).
u64 call_goal_on_stack(u32 fn, u8* stack_top, u64 pp);
//! Calls a GOAL function with 8 arguments (mips2c's jalr).
u64 call_goal8(u32 fn, const u64* args, u64 pp);
//! The same from C++ outside GOAL code: on the GOAL kernel stack (the command channel).
u64 call_goal8_on_goal_stack(u32 fn, const u64* args, u64 pp);

//! A native function for a mips2c function (the slot's thunk builds its ExecutionContext).
using Mips2CExec = u64 (*)(void* ctxt);
void* mips2c_native(Mips2CExec exec, u32 stack_size);
//! Runs a mips2c function with GOAL's 8 arguments (vita_mips2c.cpp).
u64 run_mips2c(Mips2CExec exec, u32 stack_size, const u64* args);

}  // namespace vita_kernel

//! The kernel's _format on the Vita (vita_kernel.cpp).
u64 vita_format_jak1(u64* args);
u64 vita_format_jak2(u64* args);
u64 vita_format_jak3(u64* args);

//! See goal_c_fn.h.
#define GOAL_C_FN(f) (vita_kernel::native_c_function<&f>())
