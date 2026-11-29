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
  `goalc-test` passes there (1692 tests), and Jak 1's data builds from an ISO.
  `mise run desktop:smoke` boots Jak 1 without a display and starts play at a
  continue point in each of 13 levels, unattended.
- goal2c, jak-vita's GOAL to C backend, is in goalc. On the desktop, Jak 1 runs
  in mixed mode with engine/math, geometry, collide and camera in C (788
  functions), and every frame matches goalc's code over a minute of play after a
  level jump.
- Nothing of the game runs on the Vita yet.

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
- [ ] jak-vita's batch A (engine/gfx, draw, dma, ps2, engine, data, physics; 181
      objects with the ones above, 2283 functions, 1506 loaded in C). Frames
      differ from frame 24 at `misty-start`, as in jak-vita: `draw-bones` fills
      only the model's blerc weights of a 40-float stack array
      (`new 'stack-no-clear`), and `pc-merc-draw-request` copies all 40 into the
      DMA chain, so the rest is stack garbage, which C and goalc frames leave
      differently. The renderer doesn't read it. With jak-vita's fix (bones.gc
      zeroes the 40 weights) applied locally, every frame matches. To decide:
      take that goal_src change (it changes no rendering, but touches desktop
      game code), or mask the blerc weights of merc packets in the fingerprint
      (simpler to keep, but then blerc math goes unchecked).
- [ ] The rest of Jak 1. jak-vita has 9637 of 9648 functions in C on x86-64,
      validated batch by batch with recorded play.
- [x] jak-vita's case tests in goalc-test (`Goal2C*`, 28 tests, about 8 s):
      math.gc's C against goalc's code in a harness (75 cases), and 13 engine
      files' cases printed by the runtime with goalc's code and then in mixed
      mode, line by line. One math case (`truncate 1e10`) tells goalc's arm64
      and x86 edge cases apart; the C matches arm64 with `G2C_SEM_ARM64`.
      goalc-test: 1720 tests pass in 57 s.
- [ ] A textual LLVM IR emitter beside the C one, for phase 0's comparison. The
      hook is `IR::do_codegen_c`; a second emitter adds its own hook and reuses
      the file walk and the runtime table (`goalc/c_backend/CBackend.h`).

Phase 0 spikes:

- [x] Executable memory, in Vita3K. Hardware still to run.
- [x] Memory budgets, in Vita3K. Hardware still to run.
- [ ] LLVM IR against C (goal2c) for `math.gc` and a call-heavy file, on a Vita.

## Milestones

- [ ] Phase 0: spikes on hardware (the two above, and LLVM against C).
- [ ] Phase 1: the ahead-of-time backend on desktop, in mixed mode, until all of
      Jak 1 runs translated and passes replays and level jumps.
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

Method: `mise run desktop:goal2c <folders> --jump <place>` on an M-series Mac
mini. Two runs of gk without a display, in deterministic mode: goalc's code
only, and mixed mode. Both jump to the continue point 600 frames after boot,
then follow `vita/scripts/goal2c-route.txt` (run, jump, punch, spin, crouch).
Each frame's DMA chain is hashed, masking fields the hardware ignores.

| C code                          | Functions in C | Place            | Frames compared | Differ |
| ------------------------------- | -------------: | ---------------- | --------------: | -----: |
| engine/math                     |            272 | `beach-start`    |            4486 |      0 |
| math, geometry, collide, camera |            788 | `misty-start`    |            4336 |      0 |
| math, geometry, collide, camera |            788 | `beach-start`    |            4485 |      0 |
| math, geometry, collide, camera |            788 | `village1-hut`   |            4243 |      0 |
| math, geometry, collide, camera |            788 | `training-start` |            4538 |      0 |

Functions in C count the ones loaded: functions in the debug segment (inspect
methods, `defun-debug`) only load with `-debug`, which the check doesn't use,
and the rest are in C (with the native suspend). A run takes 12 to 14 s (the
game runs about 6 times faster than real time without a display). The check does
catch a wrong translation: with `g2c_qf_mul` swapped for `g2c_qf_add` in
matrix.c, frame 1 differs. Built with goalc's x86 edge cases instead
(`--sem x86`), engine/math still matches, so the check doesn't exercise those
edge cases yet. Those two were measured standing still, before the pad script.
Flipping every float multiply to an add in the 30 functions that write pp
(mostly camera state code) changed no frame at `misty-start`, though a trap
there shows the code runs: what the check sees depends on what the jump and the
route exercise, and a still camera doesn't interpolate.

The strict hash also covers fields the hardware ignores (the 4th word of STQ,
dead stacks), which the original code leaves uninitialized. In mixed mode it
differed in 0 or 1 frames per run, varying from run to run at the same place;
goalc's code against itself (`--twice`) differed in none, in 3 runs. Likely
cause, not confirmed: goalc code now finds garbage left by C and libc code in
the vector lanes it doesn't set.

## Notes

- Vita3K on macOS always uses Vulkan through MoltenVK, and never copies GPU
  output back to the app's memory. Tests that read back frames (glReadPixels)
  see black there.
- vitaGL needs `libshacccg.suprx` from a Vita to compile shaders, in Vita3K too.
  Renderer work in Vita3K needs one, or shaders compiled ahead of time on a
  Vita.
