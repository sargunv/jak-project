#pragma once

/*!
 * @file goal_c_fn.h
 * GOAL_C_FN(f): a C function that GOAL calls, for make_function_from_c and friends. Elsewhere
 * it's the function's address. On the Vita, where GOAL code is native and calls with C calls, it
 * points to adapters that convert GOAL's 64-bit arguments to the function's parameter types
 * (game/vita/vita_kernel.h).
 */

#ifdef __vita__
#include "game/vita/vita_kernel.h"
#else
#define GOAL_C_FN(f) ((void*)f)
#endif
