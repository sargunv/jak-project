# PS Vita port

Work toward Jak 1 on the PS Vita, then Jak 2 and Jak 3, kept in this fork next
to the Android port. The plan is
[issue #3](https://github.com/sargunv/jak-project/issues/3): compile GOAL ahead
of time to 32-bit ARM, port the runtime, and draw with vitaGL. Nothing of the
game runs on the Vita yet. What's here so far is the toolchain, the emulator set
up for unattended runs, the desktop reference on macOS, goal2c (GOAL to C and to
LLVM IR) checked in the desktop game in mixed mode, and the phase 0 spikes and
bench, run in Vita3K.

[ROADMAP.md](ROADMAP.md) lists what's done, what's measured, and what's next.

[jak-vita](https://github.com/Diegoio68/jak-vita) (ISC, like OpenGOAL) is a
community port of Jak 1 to the Vita through C. Its `vita/` app and logging were
the starting point for `vita/`, its goal2c backend (GOAL to C) and desktop mixed
mode are in `goalc/c_backend/` and `game/goal2c/` (from branch `fase1-goal2c` at
`12cf2c50`), and the files that reuse its code say so.

## Layout

| Path                                                            | What                                                                                           |
| --------------------------------------------------------------- | ---------------------------------------------------------------------------------------------- |
| `vita/CMakeLists.txt`                                           | The Vita test apps, a CMake project of their own on VitaSDK                                    |
| `vita/hello/`                                                   | Draws a test pattern with vitaGL for 10 seconds (`OGVT00001`)                                  |
| `vita/spike/`                                                   | Memory and executable memory probes (`OGVT00002`, `OGVT00003`)                                 |
| `vita/bench/`                                                   | Phase 0 bench: goal2c's C against its LLVM IR (`OGVT00004`)                                    |
| `vita/replay/`                                                  | Draws a desktop frame capture with the renderer on vitaGL (`OGVT00005`)                        |
| `vita/tools/glsl-translate/`                                    | vitaGL's GLSL to Cg translator, built for the desktop (`vita:shaders`)                         |
| `vita/scripts/replay.py`                                        | Capture, desktop reference, Vita3K run and comparison (`vita:replay`)                          |
| `vita/scripts/check-vita-shaders.py`                            | Translates the shaders as the Vita does, and compiles the Cg with NVIDIA's cgc                 |
| `vita/scripts/image-diff.py`                                    | Mean difference and PSNR of two screenshots                                                    |
| `game/graphics/vitagl_compat.*`                                 | OpenGL features the renderer uses that vitaGL lacks, indexed draws sce_gxm can take            |
| `game/graphics/index_lowering.h`                                | Restarted strips to triangle lists, and 16-bit index batches                                   |
| `vita/patches/`                                                 | Patches on vitaGL's source for the renderer                                                    |
| `game/graphics/opengl_renderer/FrameCapture.*`, `FrameReplay.*` | Frame captures and their replay                                                                |
| `game/graphics/opengl_renderer/vita_glsl.cpp`                   | The shaders' declarations rewritten for vitaGL                                                 |
| `game/tools/render_replay/`                                     | `render-replay`: draws a capture on the desktop                                                |
| `vita/common/`                                                  | Logging to stdout and `ux0:data/opengoal/<app>.log`                                            |
| `vita/tools/versions.sh`                                        | Pinned VitaSDK, library packages and Vita3K, with SHA-256s                                     |
| `vita/tools/setup-*.sh`                                         | Install those into `$OG_VITA_HOME` (`mise run vita:setup`)                                     |
| `vita/tools/vita3k-run.sh`                                      | Runs a VPK in Vita3K and collects logs and screenshots                                         |
| `vita/tools/vk-screenshot`                                      | Vulkan layer that saves Vita3K's frames                                                        |
| `vita/scripts/desktop-smoke.py`                                 | Boots Jak 1 on desktop without a display and starts play                                       |
| `vita/scripts/goal2c-mixed.py`                                  | Runs goal2c's C in the desktop game and compares every frame                                   |
| `vita/scripts/goal2c-route.txt`                                 | The pad script that check plays after its level jump                                           |
| `vita/scripts/llvm-spike.py`                                    | The bench's inputs, its desktop run and the code sizes                                         |
| `goalc/c_backend/`                                              | goal2c: goalc's IR to C (`CBackend`) and to LLVM IR (`LLVMBackend`), its runtime header, tools |
| `game/goal2c/`                                                  | Mixed mode, frame fingerprints and level jumps in the runtime                                  |
| `test/goal2c/`                                                  | jak-vita's goal2c cases, run by goalc-test (`Goal2C*`)                                         |

## Setup

You need [mise](https://mise.jdx.dev) and, for Vita3K, macOS (arm64 or x86_64).
VitaSDK also installs on Linux, without the emulator tasks.

```sh
mise install
mise run vita:setup
```

`vita:setup` installs into `$OG_VITA_HOME` (default
`~/.local/share/opengoal-vita`), and mise sets `VITASDK` and `VITA3K_HOME` from
it in this repository:

- VitaSDK from the 2026.08 release series (gcc 15.2, newlib 4.1), from
  `vitasdk/autobuilds`, in `$VITASDK`.
- Libraries from that series' package snapshot, installed with the SDK's pacman:
  vitaGL, vitaShaRK, libmathneon, SceShaccCgExt, taihen, kubridge, SDL3 3.4.20
  and zlib. `vdpm install` would take whatever the series holds that day, so the
  setup installs pinned files instead. To add one, put its file name and SHA-256
  from the snapshot's `SHA256SUMS` in `versions.sh`.
- Vita3K build 4477 from `Vita3K/Vita3K-builds`, in `$VITA3K_HOME/Vita3K.app`.
  Earlier builds garble draws from large vertex buffers (Geyser Rock's tie), so
  rerun `vita:setup` after the pin changes.
- The screenshot layer, a copy of the Vulkan loader (mise's
  `conda:libvulkan-loader`) and a driver manifest for Vita3K's MoltenVK, in
  `$VITA3K_HOME/vulkan`.

Downloads are cached in `~/.cache/opengoal-vita/downloads`. Changing a pin in
`versions.sh` and running `vita:setup` again replaces the install. The setup
never replaces a `$VITASDK` it didn't install.

Vita3K needs no firmware or font package for these apps. Its log shows missing
`os0:kd/*.skprx` modules and fonts, which only matter for system dialogs.
Install firmware with `Vita3K --firmware <PSVUPDAT.PUP>` (with
`CFFIXED_USER_HOME` set as below) once an app needs it.

## Desktop reference

The desktop build is what the Vita build gets checked against: it makes the game
data, runs the REPL, and boots the game without a display. On an Apple Silicon
Mac it builds natively for arm64 (`Release-macos-arm64-clang`), and goalc and
the extractor then compile arm64 object code. You need the Xcode command line
tools (Apple clang), OpenSSL from Homebrew (for libcurl; `openssl@4` here), and
`mise install`, which brings CMake, Ninja, NASM and the clang-format that
discord-rpc's build runs.

```sh
mise run desktop:build                          # gk, goalc, decompiler, extractor, goalc-test
mise run desktop:test                           # goalc-test
mise run desktop:extract jak1 ~/Games/jak1.iso  # iso_data/jak1, decompiler_out/jak1, out/jak1
mise run desktop:smoke                          # boots Jak 1, plays at Geyser Rock
```

`desktop:build` picks the preset for the machine (`Release-linux-clang` on
Linux), and `desktop:extract` compiles for this machine's CPU unless given
`--instruction-set`. The extractor deletes `iso_data/jak1/.gitignore`; restore
it with `git checkout iso_data`.

`desktop:smoke` takes continue points from
`goal_src/jak1/engine/level/level-info.gc`, such as
`mise run desktop:smoke training-start citadel-start`. For each one, gk boots
with `--no-display -boot -fakeiso -debug` on a free port with a throwaway config
folder, a goalc REPL starts play there, and the REPL asks the game every second
which level the player is in. It prints one line per place and exits non-zero if
any didn't reach its level. Logs are in `out/desktop-smoke/<place>/`. Without a
display the game isn't held to 60 fps and runs about 12 times faster than real
time, so the 10 seconds it plays after arriving are about 2 minutes of game
time: at `snow-start` an enemy kills the idle player in that time, which it
reports as `state=target-death`. For the plain boot without the REPL,
`build/Release/bin/game/gk --no-display -g jak1 -- -boot -fakeiso` reaches the
title screen (`GAMEPLAY: enter title` in its output) in about 3 seconds.

Why native arm64 and not x86-64 under Rosetta: Rosetta 2 isn't installed on this
Mac (x86-64 binaries fail with "Bad CPU type") and installing it needs an
administrator. jak-vita's mixed mode (goal2c code swapped in beside goalc's
x86-64 code) was written for Linux x86-64 only, so macOS x86-64 wouldn't run it
either; this fork ports it to arm64 instead (below). Without Rosetta, Colima's
Linux VM runs x86-64 containers through QEMU, which is too slow to build the
project.

## goal2c and mixed mode

goal2c compiles GOAL ahead of time to C, for the Vita. It's jak-vita's backend:
it walks goalc's IR for each function before register allocation, so each
virtual register becomes a C local and the C compiler allocates registers. On
the desktop, mixed mode checks it: the game runs with some objects' functions
swapped for their C translation, from a shared library, and the rest in goalc's
code.

```sh
mise run desktop:goal2c                     # engine/math, compared at beach-start
mise run desktop:goal2c engine/geometry --jump misty-start --seconds 120
```

`desktop:goal2c` runs `vita/scripts/goal2c-mixed.py`, which:

1. Compiles the game (`(mi)`), then translates each object with
   `(asm-file "<src>" :goal2c "out/goal2c/jak1/<obj>.c")`. goalc also writes the
   object it generated, `<obj>.c.o`, which must be the game's
   `out/jak1/obj/<obj>.o` byte for byte, since the C finds statics and lambdas
   at their offsets in the loaded object. Files that differ are set aside.
2. Builds the C with `goalc/c_backend/tools/build_pc_lib.py` into
   `out/goal2c/jak1/libgoal2c_jak1.dylib`.
3. Boots the game twice without a display, with goalc's code only and in mixed
   mode, both with `GOAL2C_FINGERPRINT=1` and `GOAL2C_JUMP=<place>`. After the
   jump the player follows `vita/scripts/goal2c-route.txt` (run, jump, punch,
   spin, crouch; `--replay ''` stands still). It compares the hash of every
   frame's DMA chain until `--seconds` of game time after the jump. Logs are in
   `out/goal2c/jak1/check/`.

`--steps check --twice` compares two runs of goalc's code instead, to check that
the runs are deterministic.

goalc-test also runs jak-vita's case tests (`--gtest_filter='Goal2C*'`, cases in
`test/goal2c/`). `Goal2CTests` translates engine files into
`out/goal2c/jak1-test/`, builds math.gc's C into `test/goal2c/harness.c` and
compares 79 calls with goalc's code, and records what the other files' cases
print. `Goal2CMixedTests` (arm64 only) runs the same cases with those files in C
and expects the same output. They need the build's C compiler, and skip without
one.

The runtime's switches, all off by default and only for Jak 1
(`game/goal2c/goal2c_jak1.h`):

- `GOAL2C_LIB=<library>`: mixed mode. After an object links, its functions are
  replaced with the library's C. An object that differs from the translated one
  stays in goalc's code. The log says `[goal2c] <obj>: N functions in C`.
- `GOAL2C_FINGERPRINT=1`: deterministic mode, and
  `[fingerprint] <frame> <hash> strict <hash>` in the log each frame.
- `GOAL2C_JUMP=<place>`: with the above, start play at that continue point
  `GOAL2C_JUMP_FRAME` frames (600) after boot.
- `GOAL2C_REPLAY=<file>`: pad 0 from a script, with frames counted from when
  `*target*` exists (format in `goal2c_jak1.cpp`). `GOAL2C_RECORD=<file>`
  records pad 0 in that format, in deterministic mode.
- `GOAL2C_FN_GOAL=<name>,...`: keep these functions in goalc's code, to bisect a
  mismatch. `GOAL2C_FINGERPRINT_DUMP=<frame>` writes that frame's DMA transfers
  to `fingerprint_<frame>_<c or goalc>.bin`, to compare with `cmp`.

Deterministic mode: `__read-ee-timer` reads a virtual clock that advances 1/60 s
a frame, the EE waits for IOP loads (`RpcBusy`) so each finishes on the same
frame, and the sound info the game reads (`*sound-iop-info*`, the stream
position cutscenes follow) is computed from the game's stream commands instead
of the audio actually played. Run without `-debug`: debug text changes every
frame. The masked hash leaves out fields the hardware ignores that the original
code leaves uninitialized (the 4th word of STQ) and the dead process stacks; the
strict hash keeps them, for information.

How mixed mode works on arm64 (`game/goal2c/goal2c_jak1.cpp`):

- GOAL to C: each C function gets a function object in a zone outside GOAL's
  heaps (`0x4e00000` up to the debug heap, so the heap matches an all-goalc run
  and the DMA chains can be compared). Its code jumps to a trampoline that saves
  `x20` (pp) for the C code and reloads it on return. GOAL passes up to 8
  arguments in `x0`-`x7` and AAPCS64 preserves what GOAL needs, so no argument
  shuffling. 128-bit arguments (`v1`-`v8`) go through a wrapper that takes
  arrays.
- C to GOAL: the call sets `x20`-`x22` and `x27` and goes through a pad in GOAL
  memory, so GOAL code sees a return address there (catch frames keep it as a
  32-bit GOAL address). It saves `q8`-`q15` whole: GOAL keeps only their low 32
  bits.
- Functions with a symbol or a method are replaced there. Lambdas (states,
  behaviors) are patched in place with a jump to their C entry.
- Functions that write pp (`suspend`, `with-proc`) run in C too, with jak-vita's
  native suspend, ported to arm64: `thread-suspend` and `thread-resume` of
  `cpu-thread` are replaced. GOAL's copy the used process stack to a 256-byte
  save area and restore only GOAL's callee-saved registers; C frames don't fit
  there, and C needs all of AAPCS64's callee-saved registers. The native ones
  push the whole context on the process stack and copy the stack to a host
  buffer (no size limit), and copy it back to the same address on resume. The
  kernel's context is pushed in GOAL's layout, so `return-from-thread` still
  works, with a return into the resume stub, which restores the rest (`x27`,
  `x28`, `fp`, `d8`-`d15`). A process that dies suspended frees its buffer
  through a hook on `deactivate`. `GOAL2C_SUSPEND_GOAL=1` keeps GOAL's, and
  those functions in goalc's code.

The C follows the edge cases of goalc's arm64 backend when built with
`G2C_SEM_ARM64`, which `build_pc_lib.py` sets on arm64: float compares with NaN,
`fmin`/`fmax`, float to int conversion that saturates (NaN gives 0) and the
remainder of a division by zero. jak-vita follows goalc's x86 backend there, and
that stays the default. Both pass the engine/math check, which doesn't hit those
edge cases.

## goal2c's LLVM IR

goal2c also writes textual LLVM IR (`goalc/c_backend/LLVMBackend.cpp`), for
phase 0's comparison of the two routes. It walks the same IR as the C and keeps
its runtime ABI (the tables, symbols, statics and values in each register), so
the two can be swapped file by file and compared bit for bit.

```lisp
(asm-file "goal_src/jak1/engine/math/math.gc" :goal2c "math.c" :goal2ll "math.ll")
```

writes `math.ll` (native calls, for the Vita and the harness), `math-mixed.ll`
(calls through the runtime, for desktop mixed mode) and `math-gpr32.ll` (32-bit
GPRs, only to measure their cost, like the C's `G2C_GPR32`). In the IR:

- GPRs are `i64`. Integer math wraps, every widening is an explicit `sext` or
  `zext`, shift counts are masked, and 32-bit division calls helpers that give
  goalc's result for a zero divisor (LLVM's `sdiv` by zero is undefined).
- `VECTOR_FLOAT` registers are `<4 x float>` and `INT_128` ones `i128`, with
  bitcasts between them. 128-bit arguments and returns are `<4 x float>`, so on
  ARMv7 they travel in NEON registers.
- Each register is an `alloca`, zeroed at entry like the C's locals, and clang's
  mem2reg turns them into SSA values. GOAL memory is `getelementptr` from the
  base, loaded once per function.
- Edge cases (NaN compares, `fmin`/`fmax`, float to int, remainder by zero)
  follow the backend that compiled the IR, since IR has no preprocessor: goalc's
  arm64 one on an Apple Silicon Mac, the same as the C with `G2C_SEM_ARM64`.
  Float to int is `llvm.fptosi.sat` there, one `vcvt` on ARMv7.
- No target triple or data layout: clang supplies them (`-Wno-override-module`),
  so the same file builds for the desktop and ARMv7.

On the desktop, goalc-test's `Goal2CTests` also runs math.gc's IR in the harness
and builds every file's IR, and `Goal2LLMixedTests` runs the 14 files' cases in
the game with their IR instead of their C (both need the compiler to be a clang,
and skip otherwise). `mise run desktop:goal2c --llvm` runs the game check from
the IR (`build_pc_lib.py --llvm` builds `<obj>-mixed.ll` instead of `<obj>.c`).

For the Vita, clang 23.1.6 (mise's `conda:clang`, only on `PATH` in
`vita:bench`) compiles the IR with
`--target=armv7a-none-eabihf -mthumb -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -O2`,
and VitaSDK links it with the rest. `-mthumb` matters:
`--target=thumbv7a-none-eabihf` alone still gives ARM code for IR input.

## The phase 0 bench

```sh
mise run vita:bench    # desktop check, code sizes, bench.vpk, a run in Vita3K
```

It runs `vita/scripts/llvm-spike.py`, which translates math.gc (scalar math),
vector.gc (128-bit vector math) and res.gc (method calls through type objects,
64-bit work on names and tag pairs, 128-bit arguments, a sort) both ways into
`out/goal2c/vita-bench/`, builds and runs the bench on the desktop, and counts
each file's bytes of code for ARMv7 with gcc and clang (`sizes.txt`). Then it
builds `out/build/vita/bench.vpk` (`OGVT00004`) and runs it in Vita3K.

The bench (`vita/bench/bench.c`) links four variants of the three files: C and
LLVM IR, with 64-bit GPRs and again with 32-bit ones. Each gets its own fake
GOAL memory with the same layout: symbols with their name strings, the segments
of goalc's objects (so statics hold their constants), type objects with method
tables, a res-lump with 30 tags. It runs 599 calls, one at a time in every
variant, and checks that C and LLVM return the same and leave the same memory
after each call, and math.gc's calls against goalc's results from goalc-test
(`out/goal2c/jak1-test/math_reference.txt`). Then it times 23 functions (ns per
call, the median of 7 runs of at least 20 ms, the variants alternated) and
prints the code sizes. The log is `ux0:data/opengoal/bench.log`; the last line
is `RESULT: OK` or `RESULT: FAIL`. It also prints whether float math flushes
denormals, which differs between NEON and VFP.

To check that the checks catch wrong code, the `mutate` step swaps one operation
at a time in the 64-bit IR (`fmul` for `fadd`, `slt` for `sge`...), up to three
per function, rebuilds the desktop bench and expects it to fail. It takes about
10 minutes and writes `out/goal2c/vita-bench/mutate.txt`:

```sh
python3 vita/scripts/llvm-spike.py --steps mutate
```

To compare the memory digests with another machine's: the desktop bench's `--fz`
flushes denormals to zero, as Vita3K does. Built with `-DBENCH_TRACE`, the bench
logs a digest after each call, to find the first call where two machines part.

## Develop

```sh
mise run vita:build                # out/build/vita/{hello,spike,spike_ext}.vpk
mise run vita:run hello            # or spike, spike_ext, or a path to a .vpk
```

`vita:run` installs the VPK in Vita3K, runs it with the SDL frontend (a plain
window that closes when the app exits), and stops Vita3K after `--timeout`
seconds (default 60). It writes `out/vita/run/<title id>/`:

- the app's log (`--log ux0:data/...`; the test apps' by default), also printed,
- `vita3k.log`, which has what the app printed to stdout, and `errors.txt`,
- `screenshot-<n>.png` and `screenshot.png`: the window `--screenshot-at`
  seconds after Vita3K started (default 4, 0 for none).

It exits non-zero if the app didn't exit with code 0 by itself, a log is
missing, or a screenshot failed. `vita3k-run.sh --config 'texture-cache: false'`
sets more of Vita3K's config keys, and `OG_VITA3K_STATE=<folder>` gives a run a
Vita3K state (config, log, memory card) of its own, so runs of different apps
can share the machine.

### How Vita3K runs unattended

- Vita3K keeps its config, logs and memory card under the home folder. The run
  sets `CFFIXED_USER_HOME=$VITA3K_HOME/home`, which macOS honors, so this Vita3K
  never touches one you use yourself. The memory card is
  `$VITA3K_HOME/home/Library/Application Support/Vita3K/Vita3K/fs/ux0`.
- Each run writes a few keys into Vita3K's `config.yml` (no Discord, no update
  check), deletes the app's install and logs, and installs the VPK again.
- Vita3K has no screenshot command, capturing its window needs the screen
  recording permission, and on macOS Vita3K never copies GPU output back to the
  app's memory (it turns memory mapping off for MoltenVK), so an app can't read
  its own frame either. Instead, the run points Vita3K and SDL at the Vulkan
  loader in `$VITA3K_HOME/vulkan` (`SDL_VULKAN_LIBRARY`,
  `DYLD_FALLBACK_LIBRARY_PATH`, `VK_DRIVER_FILES`) and enables the
  `VK_LAYER_OPENGOAL_screenshot` layer, which copies a presented image to a BMP
  when a trigger file appears (`OG_VK_SCREENSHOT_TRIGGER`) or at given presents
  (`OG_VK_SCREENSHOT_FRAMES`). Screenshots work with the window hidden.
- Vita3K's timing isn't the Vita's, so it measures nothing about speed.

## The renderer

The Vita draws with this fork's OpenGL ES renderer on
[vitaGL](https://github.com/Rinnegatamante/vitaGL), built from source at the
commit `versions.sh` pins (`vita/CMakeLists.txt`). `game/graphics/gl.h` picks
`vitagl_compat.h` on `__vita__`. The renderer can be checked before the game
runs on the Vita, from frame captures.

### Frame captures

`OG_FRAME_CAPTURE_FRAMES=1400` makes the desktop game save `frame-01400.fcap`
(in `OG_SCREENSHOT_DIR`): the parts of EE memory the renderers read that frame
(the DMA chain, the texture pages its uploads describe, merc's bone matrices),
the texture pool's VRAM slots, and the levels loaded and looked up.
`render-replay` draws a capture without the game:

```sh
build/Release/bin/game/render-replay frame-01400.fcap -o replay.png --width 960 --height 544
```

At Geyser Rock its screenshot is identical to the game's own. In deterministic
mode (`GOAL2C_FINGERPRINT=1`, `GOAL2C_JUMP=<place>`) the same frame number gives
the same frame on every run.

```sh
mise run vita:replay                                  # Geyser Rock, frame 1400
mise run vita:replay --place beach-start --frame 1500
```

runs `vita/scripts/replay.py`: it captures the frame, draws the reference with
`render-replay` at 960x544, keeps only the levels the frame needs (it drops each
level whose absence leaves the desktop frame identical; Geyser Rock looks up
Sandover but draws nothing from it), copies the capture, `levels.txt` and the
levels' fr3 files to a Vita3K memory card of its own
(`$VITA3K_HOME/home-replay`, through `vita3k-run.sh`'s `OG_VITA3K_STATE`), runs
`replay.vpk` there, takes a screenshot and compares it with the reference
(`report.json`: mean difference per channel and PSNR). Output is in
`out/vita/replay/<place>-<frame>/`. The app writes
`ux0:data/opengoal/replay.log` and the renderer's log `replay-lg.log`; building
with `cmake -S vita -B out/build/vita -DOG_VITA_GL_TRACE=ON` also logs its
uploads, draws and large allocations. Without `libshacccg.suprx` the app only
reads the capture and the levels and stops. The screenshot is taken once the app
logs that it drew the frame 30 times (or for 5 s).

`--only` draws one kind of bucket renderer on both sides (`tfrag`, `tie`,
`shrub`, `merc`, `generic`, `sprite`, `ocean`, `other`, or a renderer's name
such as `sky` or `l0-tfrag-tie`; texture uploads always run), to find which one
differs:

```sh
mise run vita:replay --steps desktop,vita --only tie
```

`render-replay` takes the same `--only`, and `--no-multidraw` (the Vita's mode:
one draw per background draw, from an index list made each frame).
`render-replay --unpack-hashes out/jak1/fr3/training.fr3` prints a hash of each
background tree as the loader unpacks it; the replay app logs the same hashes
(`unpack:` lines) when `ux0:data/opengoal/replay/unpack-hashes` exists, and the
tie vertex buffers as vitaGL holds them (`gpu:` lines) with `.../gpu-hashes`.

### Draws on sce_gxm

`vitagl_compat.cpp` changes indexed draws that sce_gxm can't take as they are:

- sce_gxm has no primitive restart, so strips and fans with `UINT32_MAX` in
  their indices become triangle lists (`index_lowering.h`, tested in
  `goalc-test`).
- Those, and draws with indices past 65535 (a Geyser Rock tie tree has 418,908
  vertices), are drawn in batches of 16-bit indices. Each batch's attributes
  point at its first vertex through a "view" buffer: sce_gxm holds attribute
  offsets in 16 bits.
- Lists in `GL_STATIC_DRAW` buffers are lowered once per draw range and kept in
  buffers of their own; those uploaded each frame are lowered at each draw.

The background renderers draw in single-draw mode on the Vita (`no_multidraw`):
one draw per tfrag, tie or shrub draw instead of a loop of small ones.

vitaGL is built with a patch (`vita/patches/vitagl-fbo-depth-store.patch`) that
keeps a framebuffer's depth when another framebuffer is drawn to in between.
sce_gxm drops depth at the end of a scene, and the ocean, sky and eyes render to
textures mid-frame.

### Shaders on the Vita

vitaGL translates GLSL to Cg with text substitutions and `libshacccg` compiles
the Cg on the device. Its translator reads GLSL ES 1.00 declarations
(`attribute`, `varying`, `gl_FragColor`), and the Vita's attributes and varyings
are floats, so on `__vita__` `Shader.cpp` runs each shader through
`vita_glsl.cpp`, which rewrites the declarations, and puts `prelude_vita.glsl`
in place of `#version`:

- Integer attributes and varyings become floats named `og_<name>`, and `main()`
  converts them to an integer with the original name (and back, for vertex
  outputs). Integer attributes are read normalized, so each declaration says its
  width (`// u8` or `// u16`): Vita3K turns unnormalized ones into Vulkan
  formats MoltenVK can't use.
- Unsigned types and literals become signed ones.
- 1D textures are 2D textures 128 texels wide and 64 high (the Vita's textures
  are at most 4096 wide, the time of day palettes 8192).
- Merc's bones are a `vec4` array in a named uniform block (`bones`).

```sh
mise run vita:shaders                     # translate what Jak 1 draws
python3 vita/scripts/check-vita-shaders.py --cgc ssh:<linux host>   # and compile it with cgc
```

`vita:shaders` builds `vita/tools/glsl-translate` from vitaGL's own translator
and writes each shader's GLSL and Cg to `out/vita-shaders/`. With `--cgc`,
NVIDIA's Cg compiler 3.1 (x86-64, so a Linux machine here) compiles the Cg as a
stand-in for libshacccg: close, not the same. The real check is the app's
`replay-lg.log`, which has libshacccg's messages for each shader.

Things vitaGL needs from the shaders: no `switch`, no integer division with a
variable denominator, no identifier containing `uniform` (its uniform block pass
crashes), no variables named `s`, `t` or `st` next to `x`, `y` or `xy` (its
header defines those).

### Shaders in Vita3K

vitaGL compiles shaders on the device with `libshacccg.suprx`, which isn't part
of the firmware: players extract it from their Vita with
[ShaRKF00D](https://github.com/Rinnegatamante/ShaRKF00D). Without it, vitaGL can
clear but not draw with shaders, so `hello` draws its pattern with scissored
clears. To draw with shaders in Vita3K, copy a `libshacccg.suprx` from a Vita to
`ur0:data/` on Vita3K's memory card (`vita:replay` copies it from there to its
own). Never commit it.

### On a Vita

Install a VPK with VitaShell, or with
[vitacompanion](https://github.com/devnoname120/vitacompanion) over FTP (port
1337). The apps write their logs to `ux0:data/opengoal/`. The apps are unsafe
homebrew (`vita_create_self ... UNSAFE`), which the spikes need for the kernel
memory calls.

The bench (`bench.vpk`, "OpenGOAL bench") sets the CPU to 444 MHz, shows nothing
on screen and exits by itself after a minute or less; its results are in
`ux0:data/opengoal/bench.log`. `spike.vpk` and `spike_ext.vpk` also exit by
themselves and write `spike.log` and `spike_ext.log` there.

The replay app (`replay.vpk`, "OpenGOAL replay") needs `libshacccg.suprx` in
`ur0:data/` (ShaRKF00D puts it there) and what `vita:replay` stages, from
`out/vita/replay/training-start-1400/` and `out/jak1/fr3/`:
`ux0:data/opengoal/replay/capture.fcap`, `ux0:data/opengoal/replay/levels.txt`,
and `GAME.fr3` and `training.fr3` in `ux0:data/opengoal/out/jak1/fr3/`. It
compiles the shaders (a minute or so), draws the frame for 20 s and exits; its
log is `ux0:data/opengoal/replay.log` (frames drawn in 20 s), and a screenshot
(PS + START) compares with `desktop.png` through `vita/scripts/image-diff.py`.
