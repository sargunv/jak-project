/*!
 * @file LLVMNarrow.h
 * Narrowing (phase 2 of the Vita plan, decision 3 in issue #3): keeps a GOAL register in 32 bits
 * where that gives the same results as goalc's 64 bits.
 *
 * goal2ll (LLVMBackend.h) emits every GPR as an i64 alloca (%vN). This pass looks at a finished
 * function's IR and changes some of those allocas to i32. A register is kept in 32 bits when
 * either:
 *
 * - every value written to it is a sign-extended 32-bit value (S: loads of int32 and smaller,
 *   32-bit products and quotients, float bits, symbols...) or every one is a zero-extended one
 *   (Z: uint32 and pointer loads, symbol and static addresses). Reads widen it back with sext or
 *   zext, so they see exactly goalc's value; or
 * - no read of it needs its upper 32 bits: they only flow into 32-bit stores, 32-bit math (the low
 *   bits of +, -, *, and, or, xor and << depend only on the low bits of their operands), shift
 *   counts, int to float, and, with ptr32, GOAL addresses (on a 32-bit target, base + address
 *   wraps at 32 bits anyway).
 *
 * Both are exact: the narrowed code computes what the 64-bit code does wherever the result is
 * observed. LLVM then folds the extensions into 32-bit arithmetic, compares and phis.
 *
 * An optional assumption, by GOAL type: `assumed` gives a register's class without proof (the
 * plan's "pointers into GOAL memory are below 2^31"). That is not exact for a pointer variable
 * that holds something else, so it's a separate switch (LLOptions::narrow_types).
 */
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "common/common_types.h"

namespace goal2c {

//! Classes of a 64-bit value: it equals the sign (S) or zero (Z) extension of its low 32 bits.
enum NarrowClass : u8 { kNarrowS = 1, kNarrowZ = 2 };

struct NarrowInput {
  //! The function's instructions, labels and comments, without indentation. Rewritten in place:
  //! loads of a narrowed register widen, stores truncate.
  std::vector<std::string>* lines = nullptr;
  //! The i64 registers (%vN) that may be narrowed.
  std::set<int> candidates;
  //! Registers whose class is assumed from their GOAL type (not proven).
  std::map<int, u8> assumed;
  //! The target's pointers are 32 bits (the Vita): GOAL addresses need only their low 32 bits.
  bool ptr32 = false;
  //! Values (as in the lines, or constants) whose classes to report in query_classes: what is
  //! proven of each before any narrowing (0: nothing).
  std::vector<std::string> query;
  std::vector<u8>* query_classes = nullptr;
  //! A register whose address is taken reads as unknown (something may write it through the
  //! address), for query_classes.
  bool taken_unknown = false;
};

struct NarrowStats {
  int candidates = 0;
  int by_value = 0;  // every write is S or Z
  int by_use = 0;    // no read needs the upper bits
  int by_type = 0;   // assumed from the GOAL type
};

//! Decides which registers to narrow and rewrites the lines. Returns register -> how its reads
//! widen (kNarrowS: sext, kNarrowZ: zext).
std::map<int, u8> narrow_registers(NarrowInput& in, NarrowStats* stats = nullptr);

}  // namespace goal2c
