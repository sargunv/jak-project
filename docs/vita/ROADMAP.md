# Vita roadmap

What works, what's measured, and what's left before Jak 1 is playable on a PS
Vita. The plan and its phases are in
[issue #3](https://github.com/sargunv/jak-project/issues/3). Jak 2 and Jak 3
come after Jak 1.

## Status

- VitaSDK, its libraries and Vita3K install from pinned versions with
  `mise run vita:setup`, on macOS.
- A hello world VPK builds, runs in Vita3K and draws with vitaGL. A mise task
  runs any VPK in Vita3K without a human and saves its logs and screenshots.
- The phase 0 memory and executable memory spikes run in Vita3K. Their results
  below are provisional until they run on a Vita.
- The desktop reference builds natively on an Apple Silicon Mac (arm64),
  `goalc-test` passes there (1734 tests with CI's filter, the 42 goal2c ones
  included), and Jak 1's data builds from an ISO. `mise run desktop:smoke` boots
  Jak 1 without a display and starts play at a continue point in each of 13
  levels, unattended.
- goal2c, jak-vita's GOAL to C backend, is in goalc. On the desktop, all of Jak
  1 runs in mixed mode in C (10022 functions) except 11 kernel functions, and
  `mise run desktop:goal2c-suite` passes: every frame's DMA chain and game state
  match goalc's code for a minute after a jump to each level, and over 3 minutes
  of recorded play from boot.
- The backend is goal2c's LLVM IR (the user's decision, ahead of hardware
  numbers). Mixed mode and the suite build the game from the IR by default; the
  C is still written from the same walk and builds with `--c`. The phase 0 bench
  builds both routes into one VPK, links clang's objects with VitaSDK, and runs
  in Vita3K with both agreeing. LLVM's code is 43% smaller over math.gc,
  vector.gc and res.gc. Speed on a Vita is still to measure.
- Nothing of the game runs on the Vita yet.
- The Android build still compiles with the goal2c hooks: `android:native`
  builds arm64 in full (NDK 30.0.16248370). On this Mac its x86_64 pass stops at
  the NDK's yasm, an x86-64 binary that needs Rosetta 2, so there only the files
  goal2c adds or touches were compiled. Linux and Windows are still unchecked.

## Next

1. Run `spike`, `spike_ext` and the bench on a Vita (steps at the end of
   [the bench's results](#goal2cs-c-against-its-llvm-ir-phase-0) and in the
   README's [On a Vita](README.md#on-a-vita)). Their numbers replace the Vita3K
   ones here. The backend is already chosen (LLVM IR); the bench now only says
   how fast it is.
2. Native versions of the 11 kernel functions, for ARMv7 as well as arm64:
   jak-vita's plan (`docs/notas/diseno_kernel_arm.md` there) is three primitives
   (a minimal setjmp/longjmp that saves AAPCS's callee-saved registers, running
   a function on a given stack, and the stack copy of the native suspend) with
   the 11 in C on top, and goal2c recognizing `enter-state`'s and `deactivate`'s
   stack patterns. Check them on the desktop first, replacing goalc's in mixed
   mode under the suite, then in a Vita3K kernel test app.
3. Recorded play for the mechanics. The pad script doesn't get Jak onto the
   zoomer or the flut flut, and doesn't fight the bosses; the suite's progress
   places only load those levels with their tasks closed. Recording with a
   window works now (in deterministic mode the game sees no display, as in
   jak-vita, so a recording replays the same headless); it needs a player
   (README, "Recording play").
4. Phase 2's 32-bit values, in the LLVM IR.
5. For phase 3: a Vita preset for the runtime and a memory plan (extended mode,
   a smaller GOAL memory, DXT textures).
6. For renderer work in Vita3K: a `libshacccg.suprx` from a Vita.

## How the plan changed

- **Mixed mode runs on arm64, not x86-64.** The plan had the backend target
  x86-64 for the desktop check, as jak-vita does on Linux. This Mac has no
  Rosetta 2, and Colima's Linux VM runs x86-64 only through QEMU, too slow to
  build in. So jak-vita's trampolines and native suspend are ported to goalc's
  arm64 backend. That also checks the C under an ABI closer to the Vita's.
- **One translator, two outputs.** The LLVM IR emitter sits beside goal2c's C
  emitter, reads the same goalc IR and keeps the same runtime ABI and per-file
  tables. Mixed mode, the bench and goalc-test run either one.
- **LLVM IR before hardware numbers.** The plan had the Vita bench decide
  between C and LLVM IR (decision 2). The user chose LLVM IR without waiting:
  the bench can't run on a Vita for a few days, and the Vita3K numbers already
  favor it. LLVM IR is the default for mixed mode, the suite and the Vita; the C
  output stays while it costs nothing (it shares the walk and is easier to read
  when debugging), but isn't validated each time any more.
- **Phase 0 ran in Vita3K first.** The spikes and the bench work there, and the
  numbers are provisional until a Vita runs them. So far LLVM leads: 0.57 of C's
  code size, and NEON vector math, which gcc only gives with
  `-funsafe-math-optimizations`.
- **Frames and game state.** jak-vita's check hashes each frame's DMA chain,
  which misses code whose effect isn't drawn yet. The check now also hashes the
  game state each frame (the process tree with positions, states and animation,
  the camera, game-info), chosen fields rather than whole heaps, since the game
  leaves uninitialized bytes in its heaps.
- **Uninitialized data is the main source of false differences.** C frames leave
  different garbage on the stack than goalc's, and the game reads some (blerc
  weights sent to the renderer, generic merc after the camera's line of sight
  code at robocave). The fingerprint masks what the renderer ignores,
  deterministic runs zero the DMA buffers after each frame and the dead process
  stack on each resume, and both runs share the native suspend. For the blerc
  weights the user chose jak-vita's change to `bones.gc` instead of a mask:
  `draw-bones` zeroes all 40 weights before filling the model's own, so the DMA
  hash checks blend shapes too.
- **Batches at once.** jak-vita moved Jak 1 over in nine batches. Here, once the
  runtime fixes were in (the stack scrub, the callee-saved registers across a
  throw), engine and levels went in together and the suite bisected the rest.
- **Memory is tighter than the plan assumed.** GOAL memory plus two large
  levels' renderer data doesn't fit the normal 240 MB, so phase 3 plans on
  extended mode.
- **Denormals flush in all float math in Vita3K**, VFP included, not only in
  NEON. Replays compared with the desktop must expect it; the bench's `--fz`
  reproduces it there.
- **Executable memory works in Vita3K** (16 MB), so decision 4's later step,
  code compiled on the host and sent to the Vita, stays possible.

## Done

Toolchain:

- [x] VitaSDK 2026.08 series (gcc 15.2), native arm64 on macOS, and pinned
      packages: vitaGL, vitaShaRK, libmathneon, SceShaccCgExt, taihen, kubridge,
      SDL3 3.4.20, zlib.
- [x] Vita3K build 4348, isolated from any other Vita3K install.
- [x] Unattended runs: install, run, timeout, app and emulator logs, and
      screenshots through a Vulkan layer.
- [x] `vita/hello`: vitaGL at 960x544, 60 fps in Vita3K.

Desktop reference (macOS, arm64):

- [x] `desktop:build` picks `Release-macos-arm64-clang` on Apple Silicon
      (`Release-macos-x86_64-clang` on Intel, `Release-linux-clang` on Linux)
      and builds goalc-test too. `desktop:extract` compiles for the machine's
      CPU.
- [x] `goalc-test`: 1692 tests pass on an M-series Mac mini (macOS 27), in 46 to
      60 s. It used to abort when the checkout sat inside a folder named
      `jak-project` (a git worktree here): the project path came from the last
      `jak-project` in the executable's path. It now comes from the nearest
      folder above the executable with `goal_src/` and `goalc/`. Upstreamable.
- [x] Jak 1 (NTSC v2 ISO): extract, decompile and compile with arm64 objects, in
      about 10 s. `out/jak1` is 1.7 GB: `iso` 1.3 GB, `obj` 205 MB, `fr3` 201
      MB.
- [x] Headless boot: `gk --no-display -- -boot -fakeiso` reaches the title level
      in about 3 s. `desktop:smoke` reaches the 13 continue points that
      `render:compare` visits (one per level, `training-start` to
      `citadel-start`), each in 6 to 8 s from launch, with the player standing
      in the level; all 13 take 3 min 40 s.
- [x] Native arm64 over x86-64 under Rosetta, for the desktop reference: Rosetta
      2 isn't installed on this Mac (installing it needs an administrator), and
      jak-vita's mixed mode only builds for Linux x86-64 anyway
      (`__linux__ && __x86_64__`), so macOS x86-64 wouldn't run it.
- [x] Where mixed mode runs: natively on arm64. jak-vita's call trampolines are
      ported to goalc's arm64 backend (below), which also exercises an ABI
      closer to the Vita's ARMv7. Colima's Linux VM would have run x86-64 only
      through QEMU (Rosetta for Linux needs Rosetta 2): configuring took about 3
      minutes (75 s native) and the build managed 20 of its 1405 steps in a
      minute.

Ahead-of-time backend (goal2c, from jak-vita):

- [x] `(asm-file <src> :goal2c <out.c>)` translates a file's functions to C, and
      writes goalc's object for it, which must match the game's.
- [x] Register constraints checked against the backend that compiled the IR, so
      goal2c runs from goalc's arm64 backend.
- [x] `G2C_SEM_ARM64`: the C follows the edge cases of goalc's arm64 backend
      (NaN compares, `fmin`/`fmax`, saturating float to int, remainder by zero).
      The default stays goalc's x86 backend's, as in jak-vita.
- [x] Mixed mode on arm64 (macOS; Linux arm64 should work, not tried): C entry
      objects outside the heaps, GOAL to C and C to GOAL trampolines with
      128-bit arguments, lambdas patched in place.
- [x] Deterministic runs and frame fingerprints, level jumps, pad scripts:
      `mise run desktop:goal2c`.
- [x] engine/math (15 objects, 315 functions), engine/geometry, engine/collide
      and engine/camera (62 objects, 1063 functions) in C, frames identical to
      goalc's code at `beach-start`, `village1-hut`, `misty-start` and
      `training-start`.
- [x] Functions that write pp (`suspend`, `with-proc`) in C, with jak-vita's
      native suspend ported to arm64: the stack and the whole AAPCS64 context
      saved outside the process. In the runs below, 262144 suspensions in the
      first 30 s or so, up to 162 suspended at once, stacks up to 1984 bytes
      (GOAL's save area is 256).
- [x] All of Jak 1 in C but the kernel's 11 below: 512 objects (kernel, engine,
      levels and the PC port's `goal_src/jak1/pc`), 10022 functions translated,
      4200 to 4900 of them loaded at each place (the levels loaded there, no
      debug segment). Every check of the suite passes (below). Getting there
      took, beyond jak-vita's batches: jak-vita's `bones.gc` change (zeroed
      blerc weights), masks in the DMA hash for padding that pc-port merc
      packets and shadow constants leave uninitialized, zeroed DMA buffers and a
      scrubbed process stack in deterministic runs, `x19`-`x28` saved across C
      to GOAL calls (a throw past C frames), and `(break)` translated.
- [x] The kernel functions that stay in goalc's code, as in jak-vita (they work
      on the stack and registers directly, so C can't express them): the
      asm-funcs `return-from-thread`, `return-from-thread-dead`,
      `reset-and-call`, `thread-suspend` and `thread-resume` (on the desktop the
      native suspend replaces these two), `new` of `catch-frame`,
      `throw-dispatch` and `set-to-run-bootstrap`; and three with `.push` or
      `.add` on the stack pointer: `deactivate` of `process`, `enter-state` and
      `compute-alignment!` (`method 9 align-control`). The Vita needs native
      versions of all 11 (next steps).
- [x] A game-state fingerprint next to the DMA one, compared in every check
      (README, "goal2c and mixed mode").
- [x] `mise run desktop:goal2c-suite`: translate all of Jak 1, then a jump to a
      continue point of each of the 21 levels and 6 places with the progress
      their mechanics need, 60 s of game time each, and jak-vita's recorded play
      from boot (180 s), two at a time, from the LLVM IR by default (`--c` for
      the C). It has passed from both.
- [x] jak-vita's case tests in goalc-test (`Goal2C*`, 28 tests, about 8 s):
      math.gc's C against goalc's code in a harness (79 cases), and 13 engine
      files' cases printed by the runtime with goalc's code and then in mixed
      mode, line by line. One math case (`truncate 1e10`) tells goalc's arm64
      and x86 edge cases apart; the C matches arm64 with `G2C_SEM_ARM64`.
      goalc-test: 1720 tests pass in 57 s.
- [x] goal2c's LLVM IR (`:goal2ll`, `goalc/c_backend/LLVMBackend.cpp`) beside
      the C, with the same runtime ABI, for every instruction the C translates.
      On the desktop: math.gc's 79 harness calls match goalc's, the 14 files'
      cases print the same in the game from their IR (`Goal2LLMixedTests`), and
      `desktop:goal2c` from the IR matches every frame with engine/math at
      `beach-start` (272 functions) and math, geometry, collide and camera at
      `misty-start` and `village1-hut` (788 functions, the native suspend
      included). goalc-test: 1734 tests pass in 61 s (232 s with the Mac loaded
      by other jobs, after the suite's changes).

Phase 0 spikes:

- [x] Executable memory, in Vita3K. Hardware still to run.
- [x] Memory budgets, in Vita3K. Hardware still to run.
- [x] LLVM IR against C (goal2c) for `math.gc`, `vector.gc` and a call-heavy
      file (`res.gc`), in Vita3K: the toolchain works, both agree, code sizes
      measured (below).
- [ ] The same bench on a Vita, for speed.

## Milestones

- [ ] Phase 0: spikes on hardware (memory, executable memory, LLVM against C).
- [ ] Phase 1: the ahead-of-time backend on desktop, in mixed mode, until all of
      Jak 1 runs translated and passes replays and level jumps. Done but for
      native versions of the 11 kernel functions and recorded play of the
      vehicle and boss mechanics.
- [ ] Phase 2: 32-bit values by type, validated the same way.
- [ ] Phase 3: Vita runtime. Jak 1 boots without a display and reaches a level.
- [ ] Phase 4: the Vita data bundle from an ISO, built on desktop.
- [ ] Phase 5: renderer on vitaGL, Geyser Rock first.
- [ ] Phase 6: audio and input.
- [ ] Phase 7: 30 fps on hardware.
- [ ] Phase 8: Jak 2 and Jak 3.

## Measurements

### Executable memory (Vita3K, provisional)

Method: `mise run vita:run spike`. The app allocates a code block with
`sceKernelAllocMemBlockForVM`, writes code between `sceKernelOpenVMDomain` and
`sceKernelCloseVMDomain`, syncs it with `sceKernelSyncVMDomain`, and calls it.

| Check                                      | Vita3K                             |
| ------------------------------------------ | ---------------------------------- |
| 16 MB code block                           | allocates                          |
| Another 1 MB code block beside it          | refused (`0x80024B0B`, over 16 MB) |
| ARM code (`mov r0, #42; bx lr`)            | runs, returns 42                   |
| Rewriting that code, then calling it again | runs the new code                  |
| Thumb-2 code, called with bit 0 set        | runs                               |
| Code at the end of the 16 MB block         | runs                               |

So homebrew can likely generate code at run time, in up to 16 MB, which is what
decision 4's later step (compiling REPL forms on the host and sending the code)
needs. Vita3K doesn't enforce the domain's write and execute permissions, so
only a Vita can confirm it.

Freeing a code block: vitasdk exports no `sceKernelFreeMemBlockForVM`, and
Vita3K only returns the 16 MB budget through that call, so allocate the block
once and keep it.

### Memory (Vita3K, provisional)

Method: `mise run vita:run spike` and `spike_ext`. The apps set a 16 MB newlib
heap, then allocate the largest blocks of each kind of memory until none fits,
in whole MB. `spike_ext` is the same app with `ATTRIBUTE2=12` in `param.sfo`,
the extended memory mode.

|                                                 | Normal | Extended (`ATTRIBUTE2=12`) |
| ----------------------------------------------- | -----: | -------------------------: |
| Free main memory (`sceKernelGetFreeMemorySize`) | 240 MB |                     349 MB |
| Largest main memory block (`USER_RW`)           | 240 MB |                     349 MB |
| GOAL memory (128 MB) as one block               |   fits |                       fits |
| Main memory left beside it                      | 112 MB |                     221 MB |
| CDRAM reported free                             | 112 MB |                     112 MB |
| Physically contiguous memory reported free      |  26 MB |                      26 MB |

With the 16 MB heap, that is 256 MB of main memory, or 365 MB extended. Vita3K
models those budgets from the SFO; a Vita may give different numbers. Vita3K
doesn't enforce the CDRAM and physically contiguous budgets: blocks of 512 MB of
each allocate. `sceAppMgrGetBudgetInfo` fails in Vita3K.

What a level needs beside GOAL memory: the PC renderer loads each level's `.fr3`
file (meshes and textures for the C++ renderers) into memory. Decompressed, Jak
1's are 3 to 62 MB: `citadel` 62 MB, `ogre` 44, `misty` 42, `village1` 35,
`training` 25, `GAME` 5.5 (method: the size field at the start of each file in
`out/jak1/fr3`). Two levels are loaded at a time, so GOAL memory plus two large
levels is about 128 + 105 MB, which doesn't fit 240 MB and fills most of 349 MB,
before the runtime, the renderer's buffers and audio. Ways to make room, to
weigh in phase 3: extended memory mode, a smaller GOAL memory (the PS2 retail
console had 32 MB in all; 128 MB is the devkit size), DXT textures (decision 5),
and dropping CPU copies of data once it's on the GPU.

### goal2c in mixed mode (desktop, arm64)

Method: `mise run desktop:goal2c-suite` on an M-series Mac mini shared with
other jobs. The library is built from goal2c's LLVM IR (`<obj>-mixed.ll`). Each
check is two runs of gk without a display, in deterministic mode: goalc's code
(with the library loaded and every object kept in goalc's code) and mixed mode,
with all 512 objects translated (10022 functions; the 11 kernel functions above
stay in goalc's code). A level check jumps to the continue point 600 frames
after `*target*` appears, then follows `vita/scripts/goal2c-route.txt` (run,
jump, punch, spin, crouch). `+progress` checks close tasks and set power cells
first, as jak-vita did for the zoomer, the flut flut and the final boss; the pad
script doesn't get Jak onto the vehicles, so those levels' code runs but not
their vehicle mechanics. `boot+jak-vita-route` plays jak-vita's recorded play
from boot. Each frame's DMA chain (masking fields the renderer ignores) and game
state are hashed; a check passes when every frame's two hashes match.

| Check                       | Functions translated | Frames compared | Game time compared | Result |  Took |
| --------------------------- | -------------------: | --------------: | -----------------: | ------ | ----: |
| `training-start`            |                 4620 |            4355 |             62.5 s | same   |  19 s |
| `village1-hut`              |                 4893 |            4443 |             64.0 s | same   |  20 s |
| `beach-start`               |                 4893 |            4521 |             65.3 s | same   |  21 s |
| `jungle-start`              |                 4804 |            4280 |             61.3 s | same   |  21 s |
| `jungle-tower`              |                 4885 |            4351 |             62.5 s | same   |  16 s |
| `misty-start`               |                 4988 |            4352 |             62.5 s | same   |  19 s |
| `firecanyon-start`          |                 4721 |            4265 |             61.0 s | same   |  23 s |
| `village2-start`            |                 4929 |            4216 |             60.2 s | same   |  66 s |
| `sunken-start`              |                 5155 |            4228 |             60.4 s | same   |  54 s |
| `sunkenb-start`             |                 4947 |            4205 |             60.0 s | same   | 219 s |
| `swamp-start`               |                 5125 |            4249 |             60.8 s | same   |  69 s |
| `rolling-start`             |                 5062 |            4204 |             60.0 s | same   |  82 s |
| `ogre-start`                |                 5077 |            4215 |             60.2 s | same   | 234 s |
| `village3-start`            |                 4955 |            4249 |             60.8 s | same   | 184 s |
| `snow-start`                |                 5114 |            4345 |             62.4 s | same   |  28 s |
| `maincave-start`            |                 4943 |            4277 |             61.2 s | same   |  45 s |
| `darkcave-start`            |                 4869 |            4238 |             60.6 s | same   |  31 s |
| `robocave-start`            |                 4878 |            4216 |             60.2 s | same   |  88 s |
| `lavatube-start`            |                 4882 |            4246 |             60.7 s | same   |  38 s |
| `citadel-start`             |                 5117 |            4298 |             61.6 s | same   |  44 s |
| `finalboss-start`           |                 5184 |            4346 |             62.4 s | same   |  27 s |
| `misty-bike+progress`       |                 4988 |            4243 |             60.7 s | same   |  39 s |
| `firecanyon-start+progress` |                 4721 |            4285 |             61.4 s | same   |  21 s |
| `lavatube-start+progress`   |                 4882 |            4434 |             63.9 s | same   |  24 s |
| `ogre-race+progress`        |                 5077 |            4277 |             61.2 s | same   |  28 s |
| `snow-flut-flut+progress`   |                 5114 |            4452 |             64.2 s | same   |  21 s |
| `finalboss-fight+progress`  |                 5184 |            4219 |             60.3 s | same   |  18 s |
| `boot+jak-vita-route`       |                 5010 |           10815 |            180.2 s | same   |  63 s |

All 28 of 28 checks pass from the LLVM IR: 126824 frames compared in 810 s (two
checks at a time, load average 30 to 50), 14 min 7 s for the task, translating
and building the IR included.

Functions translated count the ones loaded: functions in the debug segment
(inspect methods, `defun-debug`) only load with `-debug`, which the check
doesn't use (its text changes every frame), so those are translated but not run.
The game runs about 6 times faster than real time without a display, mixed mode
a bit slower than goalc's code (the trampolines).

How much the check catches: one float multiply changed to an add in `atan0`'s C
shows in the game state at frame 1 and in the DMA chain at frame 4; with
`g2c_qf_mul` swapped for `g2c_qf_add` in matrix.c, frame 1 differs. Flipping all
104 float multiplies in the camera functions that write pp changes neither hash
at `misty-start`: those branches don't run there. Built with goalc's x86 edge
cases (`--sem x86`), engine/math still matched, so the edge cases aren't
exercised.

The strict hash (with the fields the renderer ignores) differs between goalc's
code and mixed mode in hundreds of frames per check (578 of 2512 at
`misty-start` with batch A in C): that's the uninitialized data the masks are
for.

### goal2c's C against its LLVM IR (phase 0)

Method: `mise run vita:bench` (`vita/bench/`, `vita/scripts/llvm-spike.py`).
goalc translates three files both ways: math.gc (scalar math, and
`rand-vu-int-range`'s chain of three calls), vector.gc (128-bit vector math) and
res.gc, the call-heavy one: res-lump methods called through the type's method
table, binary search on the first 8 characters of names as a 64-bit integer,
64-bit tag pairs, 128-bit arguments and returns, integer interpolation of
`int64` data and a bubble sort. VitaSDK's gcc 15.2 builds the C with `-O2`
(Thumb-2, its default) and clang 23.1.6 builds the IR with `-O2 -mthumb`, both
for the Cortex-A9 with NEON.

Toolchain: `vita-elf-create` and `vita-make-fself` take the ELF with clang's
objects as they are. Their relocations are `R_ARM_THM_CALL`,
`R_ARM_THM_MOVW_ABS_NC`, `R_ARM_THM_MOVT_ABS`, `R_ARM_ABS32` and `R_ARM_PREL31`
(unwind tables). Their EABI attributes are compatible with gcc's (ARMv7-A, hard
float with VFP arguments, 4-byte `wchar_t`), and the linker reports no conflict.
They import only the runtime's symbols: these files need no helper from libgcc
or compiler-rt.

Correctness: 599 calls, each run in every variant before the next. After each
call, the returns are compared bit for bit (128-bit ones included) and so is all
the GOAL memory the code can write, so a function's writes are checked even when
a later call overwrites them.

| Check                                        | Desktop (arm64) | Vita3K |
| -------------------------------------------- | --------------- | ------ |
| LLVM against C, 64-bit GPRs: returns, memory | same            | same   |
| math.gc's 79 calls against goalc's results   | same            | same   |
| LLVM against C, 32-bit GPRs: returns, memory | same            | same   |

The memory hash after all calls is the same in Vita3K as on the desktop:
`7e8968a617f93520` with 64-bit GPRs. With 32-bit GPRs it differs
(`5d0aece41e7997df` on the desktop, `22de50e1be131da7` in Vita3K) because of
denormals: 32-bit GPRs mask goalc's shift by 32 to a shift by 0, so `sort!`
reads a symbol's address as the key-frame float, and those are denormals. Vita3K
flushes them to zero, so tags whose names share their first 4 characters (all
32-bit GPRs compare) stay in their first order; the desktop sorts them. The
desktop bench with `--fz` (flush to zero) gets `22de50e1be131da7`, as Vita3K
does. Found with `-DBENCH_TRACE`: page 0x4a000 (the tags) differed after the
first `sort!`.

How much the checks catch (`llvm-spike.py --steps mutate`): up to 3 operations
in each function of the 64-bit IR (101 have one) swapped for another, one per
build, 257 builds. 70 failed the checks (one by hanging). Of the 187 that
passed, 181 are in functions no case calls directly (the three files' other
functions). 6 are in functions the cases call, and were reviewed:

- `vector-lerp-clamp!` (w = 1 + 0 or 1 − 0) and `method 9 res-lump` (sign or
  zero extension of a tag index that is never negative there) change nothing.
- `vector-normalize-copy!`: goalc's divide-by-zero path, which the zero-length
  branch before it makes unreachable.
- `method 19 res-lump`: the check for `'id` and the other names that `crash!`.
- `vector=` (a 128-bit shift in its `ppach`) and `method 12 res-lump` (size 16
  against 8 in a float conversion): likely no change, not proven.

The first sweep found real gaps, now covered: `lerp-scale` and `lerp-clamp`
cases had zero for the operand a mutant changed (4 math cases added to
`test/goal2c/math_cases.txt`), and `vector=`, `vector-normalize-copy!`,
`vector-seek-3d-smooth!` and `get-property-value` on a `uint64` tag had no case
that took their other branch. The res-lump has 30 tags since (it had 24), which
is why res.gc's time below grew.

Code size: bytes of code per file (the sizes of the function symbols, from `nm`;
wrappers and link functions included):

| File      | C, Thumb-2 | LLVM, Thumb-2 | LLVM/C | C, ARM | LLVM, ARM | LLVM/C |
| --------- | ---------: | ------------: | -----: | -----: | --------: | -----: |
| math.gc   |       2026 |          1838 |   0.91 |   2608 |      2264 |   0.87 |
| vector.gc |      19754 |          8284 |   0.42 |  24640 |      9916 |   0.40 |
| res.gc    |      10972 |          8508 |   0.78 |  14920 |     12092 |   0.81 |
| total     |      32752 |         18630 |   0.57 |  42168 |     24272 |   0.58 |

With 32-bit GPRs: 29846 bytes for C (0.91 of its 64-bit size) and 16016 for LLVM
(0.86).

Timing in Vita3K, which isn't a Vita's (ns per call, summed over each file's
timed functions; the per-function table is in the bench's log):

| File      |    C | LLVM | LLVM/C |
| --------- | ---: | ---: | -----: |
| math.gc   |  264 |  239 |   0.90 |
| vector.gc | 2484 |  635 |   0.26 |
| res.gc    | 8381 | 5644 |   0.67 |

What the numbers show so far:

- Vector math is the biggest gap. LLVM does `<4 x float>` math with NEON. gcc
  won't use NEON for float vectors without `-funsafe-math-optimizations`,
  because ARMv7's NEON flushes denormals to zero, so goal2c's C does 128-bit
  operations lane by lane through a union in memory. With
  `-funsafe-math-optimizations` (which also allows other non-exact float
  changes) gcc's vector.gc is 15332 bytes; clang without NEON (`-mfpu=vfpv3`) is
  10496, so part of the gap is the C's union, not NEON.
- Denormals: in Vita3K, float math flushes them to zero in both variants, VFP
  included (the bench's probe of `1e-20 * 1e-20`), so there NEON changes
  nothing. On the desktop neither flushes. A Vita run will tell what its FPSCR
  does; either way, replays compared with the desktop need to expect it.
- Float to int: the first IR used selects for goalc's saturating conversion,
  which cost four FPSCR moves; `llvm.fptosi.sat` is exactly that conversion and
  one `vcvt`, which made `truncate` 0.66 of C's time in Vita3K (it was 1.85).
- 32-bit GPRs aren't comparable on res.gc: names then compare 4 characters, so
  the search and the sort take other paths.
- Provisional reading: the LLVM route is smaller on all three files and works
  end to end. The decision waits for the bench on a Vita.

On a Vita (to do): install the VPK with VitaShell (unsafe homebrew enabled in
HENkaku's settings). `mise run vita:bench` builds it at
`out/build/vita/bench.vpk`; the build measured here is kept outside the
repository at `~/.cache/jak-vita-port/bench/opengoal-bench.vpk` (SHA-256
`50940651…`), with its Vita3K and desktop logs beside it. Start "OpenGOAL
bench", wait until it returns to the LiveArea (about a minute or less; the
screen stays black), and copy back `ux0:data/opengoal/bench.log`. Its `check:`
lines must agree and its last line must be `RESULT: OK`; its timing table
replaces the Vita3K one above, and its `denormals` lines say whether the Vita's
VFP flushes them.

## Notes

- Vita3K on macOS always uses Vulkan through MoltenVK, and never copies GPU
  output back to the app's memory. Tests that read back frames (glReadPixels)
  see black there.
- vitaGL needs `libshacccg.suprx` from a Vita to compile shaders, in Vita3K too.
  Renderer work in Vita3K needs one, or shaders compiled ahead of time on a
  Vita.
