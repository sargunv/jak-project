# PS Vita port

Work toward Jak 1 on the PS Vita, then Jak 2 and Jak 3, kept in this fork next
to the Android port. The plan is
[issue #3](https://github.com/sargunv/jak-project/issues/3): compile GOAL ahead
of time to 32-bit ARM, port the runtime, and draw with vitaGL. Jak 1 runs on the
Vita runtime in Vita3K, all of its code native (built from goal2c's LLVM IR),
and reaches every continue point's level; desktop replays play the same there
frame for frame ([the game runtime](#the-game-runtime)). With the display,
sound, the Vita's controls and saves on a memory card, a new game plays from
boot through the intro and Geyser Rock into Sandover, and the save loads after a
restart ([playing from boot](#playing-from-boot)); the frames are close to the
desktop's ([the display](#the-display)). The renderer's replay app draws frames
captured on the desktop ([the renderer](#the-renderer)). Also here: the
toolchain, the emulator set up for unattended runs, the desktop reference on
macOS, goal2c (GOAL to C and to LLVM IR) checked in the desktop game in mixed
mode, and the phase 0 spikes and bench, run in Vita3K. Jak 2 ([Jak 2](#jak-2))
and Jak 3 ([Jak 3](#jak-3)) reach every suite place and play from New Game (into
the prison, into Spargus' arena), with a save loaded after a restart, in Vita3K
with the display, sound and the Vita's controls.

[ROADMAP.md](ROADMAP.md) lists what's done, what's measured, and what's next.

[jak-vita](https://github.com/Diegoio68/jak-vita) (ISC, like OpenGOAL) is a
community port of Jak 1 to the Vita through C. Its `vita/` app and logging were
the starting point for `vita/`, its goal2c backend (GOAL to C) and desktop mixed
mode are in `goalc/c_backend/` and `game/goal2c/` (from branch `fase1-goal2c` at
`12cf2c50`), its zeroing of `draw-bones`' blend shape weights is in
`goal_src/jak1/engine/gfx/foreground/bones.gc`, the Vita runtime's native kernel
follows its design for an ARM kernel, and the files that reuse its code say so.

## Layout

| Path                                                            | What                                                                                                 |
| --------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------- |
| `vita/CMakeLists.txt`                                           | The Vita test apps, a CMake project of their own on VitaSDK                                          |
| `vita/hello/`                                                   | Draws a test pattern with vitaGL for 10 seconds (`OGVT00001`)                                        |
| `vita/spike/`                                                   | Memory and executable memory probes (`OGVT00002`, `OGVT00003`)                                       |
| `vita/bench/`                                                   | The bench: goal2c's C against its LLVM IR, and narrowing (`OGVT00004`)                               |
| `vita/replay/`                                                  | Draws a frame capture (any game's) with the renderer on vitaGL (`OGVT00005`)                         |
| `vita/common/`                                                  | Logging to stdout and `ux0:data/opengoal/<app>.log`                                                  |
| `vita/patches/`                                                 | Patches on vitaGL's source for the renderer                                                          |
| `vita/tools/versions.sh`                                        | Pinned VitaSDK, library packages and Vita3K, with SHA-256s                                           |
| `vita/tools/setup-*.sh`                                         | Install those into `$OG_VITA_HOME` (`mise run vita:setup`)                                           |
| `vita/tools/vita3k-run.sh`                                      | Runs a VPK in Vita3K and collects logs and screenshots                                               |
| `vita/tools/vk-screenshot`                                      | Vulkan layer that saves Vita3K's frames                                                              |
| `vita/tools/glsl-translate/`                                    | vitaGL's GLSL to Cg translator, built for the desktop (`vita:shaders`)                               |
| `vita/scripts/desktop-smoke.py`                                 | Boots Jak 1 on desktop without a display and starts play                                             |
| `vita/scripts/goal2c-mixed.py`                                  | Runs goal2c's translation in the desktop game and compares every frame                               |
| `vita/scripts/goal2c-route.txt`                                 | The pad script that check plays after its level jump                                                 |
| `vita/scripts/replays/`                                         | Recorded play the suite replays from boot (jak-vita's)                                               |
| `vita/scripts/mechanics/`                                       | Pad scripts that play a mechanic after a jump (the zoomer)                                           |
| `vita/scripts/llvm-spike.py`                                    | The bench's inputs, its desktop run and the code sizes                                               |
| `vita/scripts/vita-goal2c.py`                                   | All of Jak 1's code to LLVM IR (or C) for the Vita runtime                                           |
| `vita/scripts/narrow-measure.py`                                | `.text` and instruction counts of the runtime's code, with and without narrowing                     |
| `vita/scripts/narrow-hot.txt`                                   | The per-frame GOAL functions that `narrow-measure.py --hot` counts                                   |
| `vita/scripts/vita-perf.py`                                     | Runs runtime builds through the same deterministic play and compares their `[perf]` lines            |
| `vita/scripts/vita-data.py`                                     | The Vita data bundle, onto Vita3K's memory card or into a folder                                     |
| `vita/scripts/vita-boot.py`                                     | Boots the Vita runtime in Vita3K and checks it reaches a level                                       |
| `vita/scripts/vita-suite.py`                                    | Starts play at every continue point (Jak 2, 3: their suites') in one Vita3K run, checks each level   |
| `vita/scripts/vita-replay.py`                                   | Plays a desktop pad script in Vita3K and compares every frame with the desktop's                     |
| `vita/scripts/vita-platform.py`                                 | Checks the Vita runtime's audio, input and saves in Vita3K (`vita:platform`)                         |
| `vita/scripts/vita-play.py`                                     | Plays a new game from boot into Sandover in Vita3K, and loads its save (`vita:play`)                 |
| `vita/scripts/vita-play-jak2.py`                                | Jak 2's: New Game, the intro, the prison, a save and its load (`vita:play --game jak2`)              |
| `vita/scripts/vita-play-jak3.py`                                | Jak 3's: New Game, the intro, the arena, a save and its load (`vita:play --game jak3`)               |
| `vita/scripts/vita-mechanics.py`                                | Rides the flut flut and starts the boss fights in Vita3K (`vita:mechanics`)                          |
| `vita/scripts/vita-walk.py`                                     | A frame of every level in Vita3K next to the desktop's (`vita:walk`)                                 |
| `vita/scripts/vita_session.py`                                  | Runs the Vita runtime in Vita3K and drives it through the command channel                            |
| `vita/scripts/vita-jumps.py`                                    | Boots the Vita runtime once per continue point and jumps there (Jak 2, no command channel yet)       |
| `vita/scripts/audio-compare.py`                                 | Compares two audio dumps of the same place in the game                                               |
| `vita/scripts/replay.py`                                        | Capture, desktop reference, Vita3K run and comparison (`vita:replay`)                                |
| `vita/scripts/vita-frame.py`                                    | A frame of the game runtime with the display, against the desktop's (`vita:frame`)                   |
| `vita/scripts/check-vita-shaders.py`                            | Translates the shaders as the Vita does, and compiles the Cg with NVIDIA's cgc                       |
| `vita/scripts/image-diff.py`                                    | Mean difference and PSNR of two screenshots                                                          |
| `game/vita/`                                                    | The Vita runtime: native GOAL kernel, ARMv7 assembly, platform, input, command channel, vitaGL setup |
| `vita/vitagl.cmake`                                             | vitaGL built from source with `vita/patches/`, for the runtime and the replay app                    |
| `game/sound/989snd/output_dump.*`                               | `--audio-dump`: the sound mixer's output as a WAV, and the sounds it starts                          |
| `game/graphics/vitagl_compat.*`                                 | OpenGL features the renderer uses that vitaGL lacks, indexed draws sce_gxm can take                  |
| `game/graphics/index_lowering.h`                                | Restarted strips to triangle lists, and 16-bit index batches                                         |
| `game/graphics/opengl_renderer/FrameCapture.*`, `FrameReplay.*` | Frame captures and their replay                                                                      |
| `game/graphics/opengl_renderer/vita_glsl.cpp`                   | The shaders' declarations rewritten for vitaGL                                                       |
| `game/tools/render_replay/`                                     | `render-replay`: draws a capture on the desktop                                                      |
| `goalc/c_backend/`                                              | goal2c: goalc's IR to C (`CBackend`) and to LLVM IR (`LLVMBackend`, `LLVMNarrow`), runtime header    |
| `game/vita/vita_perf.*`                                         | Per-frame CPU time of the game thread, the renderer and the audio mixer (`[perf]` lines)             |
| `game/goal2c/`                                                  | Mixed mode, frame fingerprints and level jumps in the runtime                                        |
| `test/goal2c/`                                                  | jak-vita's goal2c cases, run by goalc-test (`Goal2C*`)                                               |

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

goal2c compiles GOAL ahead of time, for the Vita. It's jak-vita's backend: it
walks goalc's IR for each function before register allocation, so each virtual
register becomes a local and the compiler allocates registers. It writes C and
LLVM IR from the same walk. LLVM IR is the backend (the user's choice, see the
ROADMAP); the C stays for reading and debugging. On the desktop, mixed mode
checks it: the game runs with some objects' functions swapped for their
translation, from a shared library built from the IR, and the rest in goalc's
code.

```sh
mise run desktop:goal2c                     # engine/math, compared at beach-start
mise run desktop:goal2c engine/geometry --jump misty-start --seconds 120
mise run desktop:goal2c-suite               # all of Jak 1, every level and the recorded play
mise run desktop:goal2c-suite --c           # the same, built from goal2c's C
```

`desktop:goal2c` runs `vita/scripts/goal2c-mixed.py`, which:

1. Compiles the game (`(mi)`), then translates each object with
   `(asm-file "<src>" :goal2c "<out>/<obj>.c" :goal2ll "<out>/<obj>.ll")` into
   `out/goal2c/jak1/` (no `:goal2ll` with `--c`). goalc also writes the object
   it generated, `<obj>.c.o`, which must be the game's `out/jak1/obj/<obj>.o`
   byte for byte, since the C finds statics and lambdas at their offsets in the
   loaded object. Files that differ are set aside.
2. Builds `<obj>-mixed.ll` (or the C) with
   `goalc/c_backend/tools/build_pc_lib.py --llvm` into
   `out/goal2c/jak1/libgoal2c_jak1.dylib`.
3. Boots the game twice without a display, with goalc's code and in mixed mode,
   both with `GOAL2C_FINGERPRINT=1`, `GOAL2C_STATE=1` and `GOAL2C_JUMP=<place>`.
   After the jump the player follows `vita/scripts/goal2c-route.txt` (run, jump,
   punch, spin, crouch; `--replay ''` stands still). It compares the hash of
   every frame's DMA chain and of the game state until `--seconds` of game time
   after the jump. Logs are in `out/goal2c/jak1/check/`.

The reference run loads the library too but keeps every object in goalc's code
(`GOAL2C_OBJ_GOAL=all`), so both runs have the native suspend, and both zero the
dead part of the process stack when a thread resumes (`GOAL2C_SCRUB_STACK=1`):
code that reads uninitialized stack reads zeros in both, not what other
processes' C or goalc frames left there (at `robocave-start`, generic merc read
what `cam-los-spline-collide` left). `--plain-reference` compares with goalc's
code alone. `--steps check --twice` compares two reference runs, to check that
the runs are deterministic. Mixed mode also runs the native kernel
(`GOAL2C_NATIVE_KERNEL=1`, below) while the reference keeps goalc's kernel
functions, so every check also compares the native kernel with goalc's;
`--goalc-kernel` keeps goalc's in mixed mode too.

When a check fails, it runs the place again to show what differs: the DMA
transfers of the first differing frame, or the process tree nodes and words of
the first frame whose game state differs (`--state-detail <frame>...` does that
alone). `--bisect` then finds the object whose C makes the difference, with the
others in goalc's code (`GOAL2C_OBJ_GOAL`); `GOAL2C_FN_GOAL` narrows it to a
function.

`desktop:goal2c-suite` (`goal2c-mixed.py --suite`) translates `kernel`,
`engine`, `levels` and `pc` (the PC port's own files), builds the library and
runs, two at a time: a jump to a continue point of each of the 21 levels and to
`demo-start` and `title-start`, `intro-start` without pad input for 120 s (the
opening cutscene, which loads the intro level), places whose mechanics need
progress (the zoomer, the flut flut, the final boss; tasks and cells from
jak-vita, set right after the jump; the route doesn't get Jak onto the vehicles,
but `misty-bike+zoomer` plays `vita/scripts/mechanics/misty-zoomer.txt`, which
drives the zoomer), each compared for 60 s of game time, three places booted
with `-debug` (`+debug`: the translated inspect methods and `defun-debug`
functions run too, 6521 functions at `village1-hut` against 4896 without), and
the recorded play from boot in `vita/scripts/replays/` (jak-vita's, 180 s
compared). res-h and level-h are translated during `(mi)` itself
(`GOAL2C_EMIT_DIR`, `GOAL2C_EMIT_ONLY`): their autogenerated inspect methods
depend on which types exist at that point, so translated afterwards their object
isn't the game's.

### Recording play

The suite replays every file in `vita/scripts/replays/`. To record one, with a
window and a controller (`GOAL2C_JUMP` and `GOAL2C_PROGRESS` as in the suite's
mechanics places, or none to start from boot):

```sh
GOAL2C_RECORD=vita/scripts/replays/snow-flut-flut.txt GOAL2C_JUMP=snow-flut-flut \
  GOAL2C_PROGRESS=17,103,105 build/Release/bin/game/gk --game jak1 \
  --config-path "$(mktemp -d)" -- -boot -fakeiso
```

Recording turns on deterministic mode, so the game sees no display even with a
window (its size and resolutions would change the camera) and runs on the
virtual clock. The pad rests until the jump. The file gets the jump and progress
lines, so the suite replays it the same way. Close the window to stop.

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
  stays in goalc's code. The log says `[goal2c] <obj>: N functions translated`,
  then how many stay in goalc's code and why: they write pp (without the native
  suspend), jump through the kernel (without the native kernel), are in a debug
  segment that wasn't loaded (no `-debug`), are kept by `GOAL2C_FN_GOAL`, or are
  too short to patch. The check prints the totals and fails if any function is
  too short to patch, since its translation would never run.
- `GOAL2C_FINGERPRINT=1`: deterministic mode, and
  `[fingerprint] <frame> <hash> strict <hash>` in the log each frame.
- `GOAL2C_JUMP=<place>`: with the above, start play at that continue point
  `GOAL2C_JUMP_FRAME` frames (600) after boot.
- `GOAL2C_REPLAY=<file>`: pad 0 from a script, with frames counted from when
  `*target*` exists (format in `goal2c_jak1.cpp`). `GOAL2C_RECORD=<file>`
  records pad 0 in that format, in deterministic mode.
- `GOAL2C_STATE=1` (with `GOAL2C_FINGERPRINT`): `[state] <frame> <hash>` each
  frame, a hash of the game state, below. `GOAL2C_STATE_DETAIL=<frame>,...` logs
  each node's hash at those frames and writes the words hashed to
  `state_<frame>_<c or goalc>.bin`.
- `GOAL2C_FN_GOAL=<name>,...` and `GOAL2C_OBJ_GOAL=<object>,...` (or `all`):
  keep these functions or objects in goalc's code, to bisect a mismatch.
  `GOAL2C_FINGERPRINT_DUMP=<frame>` writes that frame's DMA transfers to
  `fingerprint_<frame>_<c or goalc>.bin`. `GOAL2C_DUMP_PREFIX` names the dumps.
- `GOAL2C_PROGRESS=<task>,...` and `GOAL2C_CELLS=<n>` (with `GOAL2C_JUMP`):
  close those tasks' stages and set the power cells right after the jump.
- `GOAL2C_SCRUB_STACK=1`: in deterministic mode with the native suspend, zero
  the dead part of the process stack on each resume.
- `GOAL2C_NATIVE_KERNEL=1` (with `GOAL2C_LIB`): the kernel's asm functions in
  C++ (below). Without it, `deactivate`, `enter-state` and `compute-alignment!`
  stay in goalc's code, since their C jumps through the native kernel.

Deterministic mode: `__read-ee-timer` reads a virtual clock that advances 1/60 s
a frame, the EE waits for IOP loads (`RpcBusy`) so each finishes on the same
frame, and the sound info the game reads (`*sound-iop-info*`, the stream
position cutscenes follow) is computed from the game's stream commands instead
of the audio actually played. Without a display, each frame's DMA buffers are
zeroed once the chain is sent, so bytes a packet leaves unwritten are the same
in every run. With `-debug` (`--debug`) the debug segments' functions run too;
without a display their text doesn't reach the DMA chain. The masked hash leaves
out fields the renderer ignores that the original code leaves uninitialized, and
the strict hash keeps them, for information:

- the 4th word of STQ, and the dead process stacks;
- in pc-port merc packets, the parts of qwords the packet doesn't fill;
- `shadow-vu1-constants`' fog y, z and w (only x is set).

`draw-bones` used to send stack garbage too: it keeps 40 blend shape weights in
a `'stack-no-clear` array, fills only the model's `blend-target-count` and sends
all 40. As in jak-vita, `bones.gc` now zeroes the array first (a Vita port
change, commented there), so the hash checks every weight.

The game-state hash covers what the game computes whether or not it's drawn:
every node of the process tree in tree order (type, name, and for a process its
pid, status, mask, state, next state, entity and heap use; for a
process-drawable also its root's position, rotation, scale and velocities, its
state time and its active animation channels), all the fields of the camera's
processes, `*game-info*` with its perm lists, and `*math-camera*`. It hashes
chosen fields, not whole heaps: the game leaves uninitialized bytes there (an
event's unset parameters stored in a field, joint channels past the active ones,
a dead thread's stack save area), which differ between C and goalc frames
without changing the game. A function value that is a C entry hashes as the
goalc function it replaced. A float multiply changed to an add in `atan0`'s C
shows in the state at frame 1 and in the DMA at frame 4.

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
  32-bit GOAL address). It saves `q8`-`q15` whole (GOAL keeps only their low 32
  bits) and `x19`-`x28`: a `go` in a process's init throws to
  `run-function-in-process`'s catch frame past C frames, which then never
  restore what they saved, and GOAL's catch only restores GOAL's saved
  registers. Before, swamp-bat's `init-from-entity!` lost `x28` that way.
- Functions with a symbol or a method are replaced there. Lambdas (states,
  behaviors) are patched in place with a jump to their C entry:
  `movz`/`movk x16` and `br x16` (20 bytes), or `ldr x16, #8`, `br x16` and the
  address as a literal for the 15 lambdas of 16 bytes. Every Jak 1 lambda is at
  least 16 bytes long.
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
- The native kernel (`GOAL2C_NATIVE_KERNEL=1`) replaces the kernel's 8 asm
  functions: `thread-suspend`, `thread-resume`, `return-from-thread`,
  `return-from-thread-dead`, `reset-and-call`, `set-to-run-bootstrap`, `new` of
  `catch-frame` and `throw-dispatch`. It is jak-vita's design for its ARM kernel
  (`docs/notas/diseno_kernel_arm.md` there), the one the Vita runtime builds on
  its ARMv7 primitives: C++ on three primitives, a context save and jump (a
  setjmp/longjmp of AAPCS's callee-saved registers) and a call on another stack.
  The kernel's context is saved when it resumes a thread or calls
  `reset-and-call`, and the return functions jump back to it. A suspend saves
  the thread's context and copies its stack out, as above; a thread set up by
  `set-to-run` starts its function on its stack. A catch frame keeps an id in
  its register area and its context on the host (an arm64 context doesn't fit
  the frame; an ARMv7 one does), so a frame copied out with its stack still
  works. goal2c translates the other three (`deactivate`, `enter-state`,
  `compute-alignment!`): their writes to `sp` and `lr` before a `.jr` become
  `g2c_rt_jr(target, sp, lr, a0..a3)` (`goal2c_rt.h`), which the native kernel
  does: a jump to `return-from-thread`, or a new state's code run on the reset
  stack, then `return-from-thread-dead`. Every Jak 1 function then runs
  translated or native except the objects' top levels.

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
and skip otherwise). `mise run desktop:goal2c` runs the game check from the IR
(`build_pc_lib.py --llvm` builds `<obj>-mixed.ll` instead of `<obj>.c`), and
`--c` from the C.

For the Vita, clang 23.1.6 (mise's `conda:clang`, only on `PATH` in
`vita:bench`) compiles the IR with
`--target=armv7a-none-eabihf -mthumb -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -O2`,
and VitaSDK links it with the rest. `-mthumb` matters:
`--target=thumbv7a-none-eabihf` alone still gives ARM code for IR input.

## Narrowing and typed calls

Phase 2 of the plan, in goal2c's LLVM IR: GOAL registers in 32 bits where that
doesn't change a result, and 32-bit arguments and returns by GOAL type. Both are
off unless asked for in goalc's environment, and `vita:runtime` turns them on
for both games:

```sh
mise run vita:runtime                       # --narrow 1 --typed 1, the default
mise run vita:runtime --game jak2           # the same for Jak 2
mise run vita:runtime --narrow 0 --typed 0  # 64-bit GPRs and calls, as before
GOAL2C_TYPED_CLASSES=Pf mise run vita:runtime  # pointer-like arguments all 64-bit
GOAL2C_CHECK_WIDE=1 mise run vita:runtime      # log typed calls that drop an upper half
GOAL2C_NARROW=1 GOAL2C_TYPED_CALLS=1 build/Release/bin/goalc/goalc ...  # by hand
```

- **Narrowing** (`GOAL2C_NARROW`, `goalc/c_backend/LLVMNarrow.h`) looks at each
  translated function's IR and turns an `i64` register into an `i32` one when
  every value written to it is a sign- or zero-extended 32-bit value (loads of
  32 bits and less, products, quotients, float bits, symbols and statics), or
  when nothing that reads it needs its upper half (32-bit stores, the low bits
  of `+ - * and or xor <<`, shift counts, and on the Vita GOAL addresses, which
  wrap at 32 bits anyway). Both are exact. Level 2 also assumes that registers
  of structure types (basics, symbols, processes) hold GOAL addresses, and level
  3 pointers too: neither holds in all of Jak 1 (below), so they're off. goalc's
  `+` on two `int32`s is a 64-bit add typed `int32`, so integer types aren't
  trusted at all.
- **The typed calling convention** (`GOAL2C_TYPED_CALLS=1`, native files only)
  gives every function whose GOAL type has pointer-like or float arguments, or a
  pointer-like return, a second entry, `<name>__t`, that takes and returns those
  as `i32`. The function object keeps the 64-bit entry in its first word, for
  the runtime and for callers that don't know the type, and the runtime puts the
  typed entry in the second word and its signature's code in the third. A caller
  that knows the callee's type (a method's declared type, a function symbol's)
  loads the code, and calls the typed entry if it matches, or else an adapter
  that calls the 64-bit entry. Mixed mode calls through the runtime, so only the
  Vita uses it. `OG_VITA_NO_TYPED=1` in the runtime's `env.txt` leaves the typed
  entries out, so every typed call goes through its adapter.
  `GOAL2C_TYPED_CLASSES` (goalc's environment, default `pPf`) picks which
  classes are 32 bits: `p` pointer-like arguments, `P` pointer-like returns, `f`
  floats, `n` `none` returns (off: callers use what such a function leaves in
  its return register). The variable is how a difference is narrowed down to one
  class. A `p` argument is 32 bits only where that's exact: GOAL code passes
  handles (a pid in the upper half) through pointer parameters, so a function
  keeps a `p` parameter 64-bit when its body reads the upper half, and a call
  keeps a `p` argument 64-bit, through the adapter, unless its value is proven
  zero-extended (`LLFunctionWriter::finish`). goalc's log counts both per file.
  `GOAL2C_CHECK_WIDE=1` makes each typed call tell the runtime when a `p`
  argument with a nonzero upper half goes to an adapter, which drops it; the
  Vita runtime logs `[vita] wide argument` with the callee.
  `GOAL2C_DEBUG_WIDE=1` prints where each unproven argument comes from.

`mise run desktop:goal2c-suite --narrow 1` checks narrowing on the desktop (the
desktop can't take level 2 or the typed convention: goal2c's stack addresses
there are 64-bit, and mixed mode calls through the runtime). The Vita's checks
are `vita:replay-check` and `vita:suite` on a `vita:runtime` build.
`goalc-test`'s `Goal2LLNarrow` tests check the pass on small IR.

To measure, translate the game once per configuration and compare the ARMv7 code
(Cortex-A9, Thumb-2, `-O2`, as the runtime build):

```sh
for n in 0 1; do for t in 0 1; do
  GOAL2C_TYPED_CALLS=$t python3 vita/scripts/vita-goal2c.py --narrow $n --out out/goal2c/vita-n$n$( ((t)) && echo t)/jak1
done; done
mise exec conda:clang@23.1.6 -- python3 vita/scripts/narrow-measure.py \
  --variants n0 n1 n0t n1t --hot vita/scripts/narrow-hot.txt
```

`vita-perf.py` runs runtime builds through the same deterministic play (the jump
and pad script of `vita:replay-check`) and averages their `[perf]` lines:

```sh
python3 vita/scripts/vita-perf.py a.vpk b.vpk [--place village1-hut] [--display]
```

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

The bench (`vita/bench/bench.c`) links four variants of the three files: C, LLVM
IR, the IR narrowed where exact, and the narrowed IR with the typed calling
convention ([Narrowing and typed calls](#narrowing-and-typed-calls)). The
narrowed IR is translated for 32-bit pointers for the Vita, and without them for
the desktop run. Each gets its own fake GOAL memory with the same layout:
symbols with their name strings, the segments of goalc's objects (so statics
hold their constants), type objects with method tables, a res-lump with 30 tags.
It runs 599 calls, one at a time in every variant, and checks that C and LLVM
return the same and leave the same memory after each call, that each narrowed
variant agrees with the 64-bit IR the same way, and math.gc's calls against
goalc's results from goalc-test (`out/goal2c/jak1-test/math_reference.txt`).
Then it times 23 functions (ns per call, the median of 7 runs of at least 20 ms,
the variants alternated) and prints the code sizes. The log is
`ux0:data/opengoal/bench.log`; the last line is `RESULT: OK` or `RESULT: FAIL`.
It also prints whether float math flushes denormals, which differs between NEON
and VFP.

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

## The game runtime

```sh
mise run desktop:build && mise run desktop:extract jak1 ~/Games/jak1.iso  # once
mise run vita:runtime   # out/build/Release-vita/game/opengoal.vpk (OGVT00010)
mise run vita:data      # the data bundle, onto the runtime's Vita3K memory card
mise run vita:boot      # boots Jak 1 in Vita3K, to the title screen
mise run vita:play      # a new game from boot into Sandover, with pad input, then the save
mise run vita:suite     # starts play at every continue point, checks each level loads
mise run vita:replay-check  # a desktop pad script in Vita3K, every frame compared
```

`vita:runtime` builds `gk` with VitaSDK from the top-level CMake project (preset
`Release-vita`): the C++ runtime, the overlord and 989snd with audio output, and
the renderer on vitaGL ([below](#the-display)), without the tools, Discord or
the terminal REPL. Every Vita change sits behind `__vita__`, `VITA` (set by
VitaSDK's toolchain file) or `OG_VITA_NO_RENDERER` (`-DOG_VITA_RENDERER=OFF`
builds without the renderer).

The Vita runs no code from GOAL memory. `vita:goal2c`
(`vita/scripts/vita-goal2c.py`, also the first step of `vita:runtime`)
translates every Jak 1 object the desktop build made to goal2c's LLVM IR into
`out/goal2c/vita/jak1/` (518 objects, 10076 functions and their top levels;
`res-h` and `level-h` during `(mi)`), checks that goalc's object for each is the
game's byte for byte, and writes `registry.c` with each file's table. goalc
writes only the native IR there (`GOAL2C_LL_VITA=1`), with what the all-native
runtime needs beyond the desktop's: each file's top level, an empty entry for
what it can't translate, `(break)` as `g2c_rt_break`, each call checking its
native pointer, and `g2c_rt_symbol_debug` for symbols only debug-segment
functions use (goalc's linker interns those only with `-debug`, and interning
moves the global heap). The pinned clang (mise's `conda:clang`) builds the IR
for the Cortex-A9 as in [goal2c's LLVM IR](#goal2cs-llvm-ir); all 518 files take
about 40 s at `-j6`. `--c` on `vita:goal2c` and `vita:runtime` builds goal2c's C
with VitaSDK's gcc instead (about 3.5 min), with `G2C_SEM_ARM64` (the edge cases
of goalc's arm64 backend, which compiled the objects), `G2C_NATIVE_PP` and
`G2C_NATIVE_CHECK`; the build uses whichever the folder holds. When the runtime
links an object it puts each function's native pointer where its code would be,
top level included, so a GOAL call reads the first word of the function object
and calls it (`game/vita/vita_kernel.cpp`). An object without C, or a call to a
function object without a native pointer, is logged
(`[vita] call to #x... without native code`) and returns 0.

What goal2c can't translate, the runtime has natively:

- The kernel's 8 asm functions: `thread-resume` and `thread-suspend` (a
  suspended process's stack is copied to a buffer outside GOAL memory and back
  to the same address, as in desktop mixed mode's native suspend; a copy is
  freed when its thread resumes, and the copies of threads killed while
  suspended are collected when the list of copies has doubled: those no thread
  in `*active-pool*`'s tree names any more, since only those threads run and
  GOAL moves processes in memory; `boot.log`'s heartbeat counts them),
  `reset-and-call`, `return-from-thread(-dead)`, `catch-frame`'s `new` (its
  context saved inside the frame, in GOAL's register area), `throw-dispatch` and
  `set-to-run-bootstrap`, on `game/vita/asm_funcs_armv7.S` (`vk_save` and
  `vk_jump`, a setjmp of AAPCS's callee-saved registers, and two ways to run
  code on another stack).
- The kernel's jumps inside translated code (`enter-state`'s jump to the new
  state's code on a reset stack, `deactivate` and `abandon-thread`'s jump to
  `return-from-thread`): goal2c turns their `.jr` into `g2c_rt_jr`, the same C
  that desktop mixed mode checks with its native kernel.
- `(break)`, GOAL's stop for the debugger: a trap on the desktop, while the
  Vita's `g2c_rt_break` logs it (`[vita] GOAL break`) and goes on.
- The C++ functions GOAL calls: `GOAL_C_FN(f)` at each registration
  (`game/kernel/common/goal_c_fn.h`) makes an adapter at compile time that takes
  GOAL's eight 64-bit arguments and converts them to `f`'s parameter types,
  which x86-64 and arm64 do implicitly and ARMv7's calling convention doesn't.
  Jak 2 and Jak 3's kernels don't use it yet.
- mips2c functions: a thunk per function builds its `ExecutionContext`.

GOAL code runs on stacks in GOAL memory, as on the PS2 (its stack variables are
GOAL addresses): the kernel on the GOAL kernel stack at the top of GOAL memory,
processes on `*dram-stack*`. C++ calls into GOAL move to the kernel stack.

Memory: the app runs in extended mode (`ATTRIBUTE2=12`, 365 MB in Vita3K). GOAL
memory is a 64 MB block of its own (the desktop's is 128 MB; retail Jak 1 uses
under 63, and there's no room for `-debug`'s debug heap). newlib's heap is 184
MB, the level heap 56 (`game/vita/vita_platform.h`) and vitaGL's main memory
pool 48, which leaves 13 MB. The level heap holds what the renderer's loader
thread allocates while it reads a level (the link wraps newlib's `_malloc_r`,
`_free_r`, `_realloc_r`, `_calloc_r` and `_memalign_r`; the loader thread is
told apart by its TLS register), so levels coming and going don't leave holes in
newlib's heap for small long-lived blocks to land in; when it's full the loader
falls back to newlib's heap, and boot.log's heartbeat says how full it is.
vitaGL also has a 96 MB pool in video memory. What doesn't fit there (most
levels' vertex buffers once textures, render targets and the per-frame buffers
are in) goes to its main memory pool, and past that to newlib's heap, in one
piece per buffer: the trees go up in pieces of at most 4 MB (Klaww's tie tree is
24 MB). In newlib's heap those buffers came and went among small long-lived
blocks until a long run had no free piece of 1 MB; in the pool only GPU data
shares the space. The new game's intro is the most a run holds: village1 next to
misty, then beach, then training, each loaded while the other is up. To fit, on
the Vita the loader decompresses a level's file as it reads it
(`Serializer::Source`), drops collision meshes (only the collision debug view
draws them, and its shader doesn't compile), and the DECI2 server's receive
buffer is 256 KB, not 32 MB. `OG_VITA_BIG_ALLOCS=<KB>` in `env.txt` logs every
allocation that big in `boot.log` with its caller, as an offset from
`vita::free_main_memory` (the link wraps `malloc`, `memalign` and
`operator new`) for `arm-vita-eabi-addr2line`. An `operator new` that fails is
always logged that way first ("new of N KB failed, from
free_main_memory+OFFSET"), and each "memory (...)" line in the game's log gives
the largest block newlib's heap has left: its free memory comes apart into
pieces as levels come and go. Each time the heap's arena grows 256 KB or more
past the largest it has been (the link wraps `_sbrk_r` too; `free` trims the top
and big per-frame buffers grow it back, which doesn't count), `boot.log` says so
with the allocation that grew it ("heap grew N KB (arena now M MB), last for S
KB from free_main_memory+OFFSET, thread T, renderer R"; R is the bucket renderer
running then, and allocations inside newlib's own stdio are put on the next
one). `OG_VITA_HEAP_MAP=<heartbeats>` in `env.txt` maps newlib's heap every that
many heartbeats: its free blocks by size, the callers of what's in use, and the
callers of the blocks right after a free block of 64 KB or more (the ones that
keep free memory apart). Callers come from a table of the live blocks outside
the heap that the wrapped allocation functions fill and `free` empties (aligned
ones too), as offsets from `vita::free_main_memory`; with `OG_VITA_HEAP_MAP` in
`env.txt` it starts in the first static constructor, so allocations before
`main` have their callers. `boot.log` also says how much of the heap is in use
at `main` (373 KB: every game's font tries and the profiler's buffer wait for
their first use on the Vita).

Logs: `ux0:data/opengoal/log/jak1.log` (the game's log), and
`ux0:data/opengoal/log/boot.log` (startup, crashes, and a heartbeat every 5
seconds with the IOP threads' states). Vita3K doesn't show what an app prints,
so the logs are files. `ux0:data/opengoal/args.txt` holds the runtime's command
line if present (`vita:data --args "..."`; add `-v` to flush the log on each
line); without it,
`--disable-ansi -g jak1 --proj-path ux0:data/opengoal --config-path ux0:data/opengoal/config --memcard-path ux0:data/opengoal/memcards/Mcd001.ps2 -- -boot -fakeiso`
(with `--no-display` in a build without the renderer). An `args.txt` that starts
with `+` adds the rest to those runtime arguments (`+ -v` flushes the log).
`ux0:data/opengoal/env.txt` sets environment variables first (`NAME=VALUE`
lines; `vita:boot --env`), such as `OG_FRAME_CAPTURE_FRAMES` and
`OG_SCREENSHOT_DIR` for frame captures made on the Vita, which `render-replay`
draws on the desktop.

The command channel (`game/vita/vita_commands.cpp`) takes commands instead of
REPL forms, from `ux0:data/opengoal/cmd/in.txt`, with results appended to
`cmd/out.txt`: `call <function> [args]`, `get <symbol>`, `set <symbol> <value>`,
`ps`, `level`, `levels`, `start <continue point>`, `pad`, `pos`, `track`,
`frames`, `where <process name or type>`, `cells`, `peek <object> <offset>` (a
field by its offset in `all-types.gc`), `poke <object> <offset> <word>...`
(writes one; `1.5f` is a float) and `walk <x> <z> [r]` (steers Jak to a point
with the left stick every frame, aimed through the camera's matrix as the game's
`read-pad` turns it back; `walked` says when he's there or stuck; `x 12` holds x
on the way, `from 8.5` only once he's within 8.5 m, for a running jump, and
`again` presses it a second time when he stops rising, the double jump's
window), and the file's comment says what each does. It's read every 10 frames,
and every frame for a second after a command. `vita:boot --place <point>` uses
it to start play at a continue point. `start` answers `busy` while a level loads
(`loading-level` isn't the global heap): the title screen loads village1 after
it begins, and a start in the middle of that load killed the title level and
then overran its heap (`misty-start`'s abort). `vita:boot --wait <s>` waits at
the title first.

`ux0:data/opengoal/env.txt` sets environment variables (`KEY=VALUE` lines),
which a Vita has no other way to set, after `emulator-env.txt`, which
`vita:data` writes into Vita3K's memory card only (`OG_VITA_BATCH_SPAN=1023`,
below): the switches of `game/goal2c/goal2c_jak1.h` work on the Vita too
(deterministic mode, frame and state fingerprints, level jumps, pad scripts,
stack scrubbing).

`vita:suite` (`vita/scripts/vita-suite.py`) boots the runtime once in Vita3K,
without the display (`--display` draws), then for each of Jak 1's continue
points (74; `halfpipe` and `test-zone` aren't on the disc) sends `start`, waits
up to 60 s for the level to be active and the player in it (a second of game
time after the start at least, counted in frames), and lets it run 10 s of game
time (`--settle`, 600 frames: without the display the game isn't paced and runs
them in about 3 s; the suite took 16 minutes when it waited in real time). A
place fails on an assert, a heap overrun, a call without native code in the
game's log, a read or write outside the Vita's memory in Vita3K's, or the
runtime stopping (Vita3K is started again for the next place). Logs per place go
to `out/vita/suite/` (`--out` names another folder: two runs at once in the same
folder overwrite each other's session logs). Places may repeat: listing them all
three times makes a soak of 222 level loads in one session. Like `vita:data` and
`vita:boot`, it uses the state folder `$VITA3K_HOME/home-runtime` unless
`OG_VITA3K_STATE` names another (one per checkout or task, so that runs at the
same time don't share a memory card). `--game jak2` does the same over the
places of Jak 2's desktop suite (53), with the levels each continue point wants,
level-group's `level-status` (method 28) and logs in `out/vita/suite-jak2/`. Jak
2's kernel logs "dkernel: ... (this is okay)" when a level defines a type the
game already has; that doesn't fail a place. The script reads only the result of
the command it sent: under load, the first command after boot can wait more than
its 15 s for the title's loads, and its late answer used to be taken for the
next command's.

`vita:replay-check` (`vita/scripts/vita-replay.py --place training-start`)
compares the Vita with the desktop frame by frame. Both runs are deterministic,
jump to the same continue point 600 frames after Jak appears and play the same
pad script (`vita/scripts/goal2c-route.txt` by default; any desktop recording
with `--replay`), the Vita's without the display as the desktop's, and log the
hashes of each frame's DMA chain and game state. The desktop's are from
`goal2c-mixed.py`'s check, run with a gk of its own (`out/build/desktop-nofma`,
built by the script) and both runs flushing denormals. Two float differences
make the runs drift apart otherwise, both measured at `training-start`
([ROADMAP](ROADMAP.md)): ARMv7's NEON (and Vita3K in all float math) flushes
denormals to zero, which shows in `*math-camera*` at frame 0; and clang fuses
`a * b + c` in the desktop's mips2c C++ on arm64, which the Cortex-A9 can't,
which moves Jak's velocity in its last bits about 6 s after the jump.
`GOAL2C_FLUSH_DENORMALS=1` sets FPCR.FZ on the desktop and FPSCR.FZ on the Vita,
and the CMake option `OG_NO_FP_CONTRACT` builds Jak 1's mips2c code with
`-ffp-contract=off` (off by default: the desktop game is unchanged). With both,
every frame matches, so the check allows no difference (`--tolerance N` lets N
state frames differ; `--plain-floats` compares with the plain desktop build to
see the drift).

The heartbeat in `boot.log` also has an `EE:` line: the kernel dispatches so far
and the GOAL process running, to tell a stuck game from a slow one.

`vita:data` (`vita/scripts/vita-data.py`) puts `out/jak1/iso` and `out/jak1/fr3`
(the renderer's levels) on the memory card of `$VITA3K_HOME/home-runtime`, a
Vita3K state folder of its own (`OG_VITA3K_STATE`), so runs of the game don't
share Vita3K's log and memory card with other apps' runs, and copies
`libshacccg.suprx` into its `ur0:data` from the default state's. `--dest DIR`
writes the bundle to a folder instead, to copy to `ux0:data/opengoal` on a Vita.
The bundle must come from the same build as the C: the runtime finds every
function at its offset in the objects. It also copies the disc's save icon
(`iso_data/jak1/DRIVERS/SAVEGAME.ICO`) for the memory card.

### The display

The game draws with the renderer on vitaGL (`game/vita/vita_display.cpp`,
`game/graphics/pipelines/opengl.cpp`'s `__vita__` parts): vitaGL at 960x544
without MSAA, where the desktop has an SDL OpenGL context. The SDL window stays,
without OpenGL, for the display and input managers. No ImGui windows, no splash
screen. Frames are paced by the display, whatever the vsync setting: each swap
waits for 60 / the target frame rate vertical blanks (30 fps waits for two). The
game sees a borderless window and would turn vsync off at 30 fps, leaving the
CPU frame limiter and tearing, so the Vita doesn't use either. `(fps 30)` in
`ux0:data/opengoal/config/OpenGOAL/jak1/settings/pc-settings.gc` runs the game
at 30 frames a second (the log says `frame pacing: every 2 vertical blanks`).
Shaders are in the VPK (`app0:`), and vitaGL caches what libshacccg compiles in
`ux0:data/opengoal/shader-cache` (a minute in Vita3K the first time, seconds
after). Vita3K translates each shader once, for the formats of the textures its
first draw samples (a one-channel texture makes every later sample one channel),
and keeps that in its own cache, `cache/shaders/<title ID>` in the state folder:
after a change to the formats a shader samples, remove that folder, or a state
keeps drawing the old way (the oracle's black disc, ROADMAP).

`vita:boot` boots with the display unless `args.txt` says `--no-display`
(`vita:boot --no-display` writes that). With the display it waits for the title
to finish loading Sandover before `--place` (a continue point started during
that load waits for it forever), takes a screenshot of Vita3K's window
`--shot-after` seconds after the place is reached, and fails on OpenGL errors
(`[vita] OpenGL error`, checked each frame and after each bucket renderer, which
the log names). `--env NAME=VALUE` writes `env.txt`, `--vita3k-config` passes a
Vita3K setting (`vita:frame --config` too). `OG_RENDER_ONLY=tfrag,tie` (in
`env.txt`) turns on only those kinds of bucket renderers, and `OG_VITA_DXT=0`
uploads level textures as RGBA8. A run with `OG_SCREENSHOT_FRAMES` draws every
frame at the screenshot's settings (960x544, no MSAA) and keeps its render FBO
for the screenshot: a render FBO made for the screenshot frame and shown in it
came out all black in about one Vita3K screenshot of ten.

Vita3K on macOS has no memory mapping (MoltenVK), so it copies each draw's
vertices, from the start of the stream to the draw's highest index, into a 64 MB
ring per scene, and skips the scene's later draws once the ring is full (its
log: `The vertex ring is full of work not submitted yet, skipping the draw`).
With 16-bit batches spanning up to 65536 vertices, that dropped 170 draws a
frame at Rolling Hills and the mountain pass (Klaww, shrubs, shadows, the
ruins). `OG_VITA_BATCH_SPAN=<n>` splits draws into batches spanning at most n +
1 vertices; `vita:data` sets 1023 in Vita3K's `emulator-env.txt`, and a Vita,
which reads vertices where they are, keeps 65534 (500 batches a frame at Rolling
Hills instead of 3000): at most, so no 16-bit batch has the index 0xFFFF.

`OG_VITA_DRAW_CHECK=1` (in `env.txt`) checks each draw before it reaches vitaGL
for what a Vita's GPU would read outside of, which Vita3K reads without
complaint: indices past the vertices the bound buffers hold, element and uniform
buffer ranges past their buffer's end, deleted or empty buffers, deleted
textures still bound, and the index 0xFFFF in 16-bit indices. Each kind is
logged once per bucket renderer (`[vita] draw check: ...`), with a line for each
frame that has any (the first 20, then one in 300) and a summary every 300
frames. Use it in Vita3K before trying a change on a Vita: a GPU crash there
freezes the Vita until it's switched off. Give it `OG_VITA_BATCH_SPAN=65535`
too, to batch draws as a Vita does.

`OG_VITA_COPY_STATS=1` (in `env.txt`, e.g. `vita:frame --env`) logs, every 60
frames, what each bucket renderer makes Vita3K copy into that ring (vitaGL gives
each vertex attribute a stream of its own, and Vita3K copies each from the
draw's lowest vertex to its highest), how much of it is vertices the draws name,
and the renderers' `glBufferData` calls of 128 KB or more. `vita:frame` and
`vita:walk` report the draws Vita3K skipped (`vita3k_skipped_draws`, the walk's
"Skipped draws").

The glow sprites' depth probes need depth textures, which the Vita doesn't have,
and their draws ended up over the scene's far pixels (the lime green and orange
skies). The Vita skips them and draws glows as if every probe passed, so glows
show through walls (`OG_VITA_GLOW_PROBES=1` runs the probes).

`vita:frame --place <point> --frame <n>` (`vita/scripts/vita-frame.py`) checks
the game's picture against the desktop's at the same frame. Both run
deterministically and jump to the continue point (`GOAL2C_FINGERPRINT`,
`GOAL2C_JUMP`), so frame n is the same frame. The desktop's reference is
`render-replay` of its capture of frame n at 960x544 with every loaded level
(`out/vita/replay/<point>-<n>/desktop-all.png`). The Vita draws frame n at
960x544 (`OG_SCREENSHOT_FRAMES`), holds it on the screen for
`OG_VITA_FRAME_HOLD` seconds after writing `frame-<n>.shown`, and Vita3K's
window is captured then: the game's own PNG, read back with `glReadPixels`, is
black in Vita3K on macOS (below, "How Vita3K runs unattended"), though it should
work on a Vita. The Vita's capture of the frame, drawn by `render-replay`, tells
a frame the Vita's game code built differently from one its renderer drew
differently. Output and `report.json` in `out/vita/frame/<point>-<n>/`. With the
display, the deterministic game's frames aren't quite the same frames on both:
the renderer's loader reads levels on a thread of its own, at the machine's
speed, so where the camera moves (Geyser Rock's start) the two views differ a
little. Compare renderers with the Vita's own frame on the desktop.

Where the music changes (`beach-start`, `jungle-start`...), the deterministic
game with a display once stopped right after `Load music`: the overlord's music
load waits for the old music to fade out, which the IOP's vblank handler does a
step at a time, once per frame shown, while the EE waited in `RpcBusy` for that
load. In deterministic sound mode the fade is skipped (it only sets the music's
volume).

`vita:walk` (`vita/scripts/vita-walk.py`) runs `vita:frame` at the first
continue point of every level (level-info.gc's order, 23 places with the title
and the demo) and puts each pair side by side, the desktop's left, in
`out/vita/walk/sheet.png`, with `walk.json` and a table (`walk.md`) of the
numbers. It takes about an hour in Vita3K. `vita:frame` reports the display
alpha in the Vita's capture (`pmode_alp`): 0 means the game itself blacked out
the screen in that frame (a continue's fade), which the runtime shows as black
and `render-replay` doesn't, so the walk draws such a place again 800 frames on
and records the frame it used.

What the Vita does to fit, measured in the ROADMAP: level textures are DXT5 with
their mipmaps down to 4x4 (vitaGL compresses whole 4x4 blocks and wrote nothing
for a smaller level: the pink and black lines along background polygons' edges),
the loader reads a level's decompressed file in place (the compressed one freed
first: no copy of 40 MB next to the level being built), unloads the levels the
game no longer wants before it loads another (the desktop keeps up to three and
unloads one only when it hasn't been drawn for 3 s), reads only the level of
detail the renderers draw (the others' trees and the collision mesh are read one
at a time and dropped), unpacks tie trees one at a time as it uploads them and
frees uploaded vertices, `Generic2` holds 150,000 vertices, sprite batches Jak
1's 2176 sprites, the renderers' per-frame buffers get no video memory until
their first draw, and GOAL memory is 64 MB (goal2c's level jump writes its data
just past the global heap there, not at 78 MB). The log's `[vita] memory` lines
(after each level's upload, the first frame and every 1800 frames) give newlib's
heap and what vitaGL holds, by where it put it (textures too), and after each
one: what each of vitaGL's pools can still give (`can still give`: allocated in
1 MB pieces and freed again, with the largest piece; `vglMemFree` is garbage in
Vita3K), the most a frame put in vitaGL's ring for per-frame data (client
indices, draws' uniforms; past it vitaGL allocates from its pools and frees 4
frames later), and the most the renderers' buffer uploads made vitaGL allocate
in a frame (each `glBufferData` of a buffer drawn in the last 4 frames gets new
storage), with that frame's biggest renderer. The first frame's line also lists
the stream buffers by renderer. A failed vitaGL allocation is logged
(`vitaGL couldn't allocate`), and so is a copy to address 0 by `sceClibMemcpy`
or `sceDmacMemcpy` (the link wraps both): the copy is skipped and its caller
logged as an offset from `og_vitagl_alloc_failed`, which
`arm-vita-eabi-addr2line -e game/gk` maps. Such a copy made Vita3K fault host
side with no word on who made it.

### Audio, input and saves

```sh
mise run vita:platform          # audio, input and save, or one of them
```

Audio: 989snd, the desktop's software mixer, mixes on a thread of its own on the
third core and plays through `sceAudioOut` (48 kHz stereo, 512 frames a buffer)
instead of cubeb. Music, sound effects and the overlord's streams all go through
it. `--audio-dump <file.wav>` (every platform, off unless given, with
`--audio-dump-seconds`) writes what the mixer makes to a WAV, and the banks it
loads, sounds it starts and streams the overlord plays to `<file>.events.txt`.
The WAV is the mixer's output, so an underrun doesn't show in it.

Without a display nothing paces the game: it runs as fast as it can, and the
IOP's vblank handler never runs. `--headless-fps 60` (every platform, off unless
given) waits for each frame and runs the vblank handler, as a display's vsync
does, so the title's intro plays at its own speed and two platforms' audio can
be compared.

Input: pad 0 comes from SceCtrl, with the display too (what SDL3's input manager
read for it is replaced, so one mapping is in use). Its buttons are in the PS2
pad's order. The shoulder buttons, which SceCtrl reports as L2 and R2 on a Vita,
are L1 and R1, Jak's shoulder buttons. The rear touchpad's quarters are L2 and
R2 (upper half) and L3 and R3 (lower half). The sticks pass through, and the
game applies its own dead zone. The command channel's
`pad <buttons> [lx ly [rx ry]] [for <n>]` holds input on pad 0 instead of the
controls, for tests. `ctrl <buttons> [lx ly [rx ry]] [touch x y]... [for <n>]`
replaces SceCtrl's sample and the rear touches instead, before the mapping, so a
test goes through the mapping too (`padread` says what the game read). Vita3K's
own controller mapping goes through SceCtrl too.

Saves: as on Android, each game's saves are the PS2 game's folder on a PS2
folder memory card, `ux0:data/opengoal/memcards/Mcd001.ps2/BASCUS-97124AYBABTU!`
for Jak 1, with `icon.sys`, the disc's icon, and eight bank files of the PS2
game's size. VitaSDK's newlib can't truncate, so the runtime appends the zeros
that pad a bank to that size. Settings are in `ux0:data/opengoal/config`
(`OpenGOAL/jak1/settings/pc-settings.gc`). VitaSDK's `std::filesystem` doesn't
count a device (`ux0:`) as a path's root, so `file_util::get_file_path` treats
such a path as absolute on the Vita; before, the game wrote its settings under
`ux0:data/opengoal/ux0:data/opengoal/config` and never found them again.

`vita:platform` (`vita/scripts/vita-platform.py`) checks all three in Vita3K:

- `audio`: dumps 45 s of audio from boot, twice from the desktop's `gk` and once
  from the Vita runtime, all without a display at 60 frames a second, and
  compares them with `audio-compare.py`, aligned on the title's music. It
  reports levels, spectra and the sounds and streams both started. The two
  desktop runs show how far apart two runs of one build are.
- `input`: starts play at `training-start`, holds the left stick forward, then
  x, and checks that Jak moved and jumped (`pos`, `track`). Then it checks the
  mapping with `ctrl` and `padread`: the shoulders read as L1 and R1, the
  touchpad's quarters as L2, R2, L3 and R3, buttons and sticks pass through, and
  the left stick forward moves Jak.
- `save`: starts play at `village1-hut`, saves to the first slot
  (`auto-save-command 'save`), checks the folder on the memory card, boots
  again, loads it from the title (`auto-save-command 'restore`), and checks that
  Jak stands in village1. Between the boots it flips `hinttitles?` in
  `pc-settings.gc`, and checks that the second boot loads the file and writes
  the flipped value back out (`write-to-file`). `--fresh-card` starts from an
  empty card and no settings.

Results are in `out/vita/platform/`.

On a Vita: copy `opengoal.vpk` and the bundle (`vita:data --dest DIR`, to
`ux0:data/opengoal`) as in [On a Vita](#on-a-vita), start OpenGOAL, and listen
to the title: the Naughty Dog intro, then the logo and the title's music. Start
opens the menu; New Game saves to a slot in `ux0:data/opengoal/memcards` and
plays the intro, and the sticks and buttons move Jak.

### Playing from boot

```sh
mise run vita:play                         # about 4 minutes in Vita3K
mise run vita:play --start training-start  # skips the menu, the save and the intro
mise run vita:play --full-intro            # watches the whole intro (6 more minutes)
```

(`--start` is for working on the later steps. It closes the intro's task as the
intro's last scene does; without that, Sandover's arrival cutscene stalled on
the intro's art for minutes.)

`vita:play` (`vita/scripts/vita-play.py`) plays Jak 1 as a player would, with
the display and sound and pad input sent through the command channel (`pad`),
not in deterministic mode. From an empty memory card it waits for the title's
"press start", presses start, New Game and the first slot (the game saves there
and starts the intro), watches 20 s of the intro and then skips its scenes with
triangle (the PC port's cutscene skip, `skip-movies?`, on by default) until Jak
stands at Geyser Rock. There it runs him forward, jumps, punches and spins him,
gives Geyser Rock's four power cells through the command channel as their
pickups do (`(adjust *game-info* 'fuel-cell <task>)`, `method *game-info* 10`;
the warp gate's switch wants them), walks him back the way he ran onto the
gate's switch and to the gate under the left stick, steered from his position
(`pos`) to the switch's and the gate's (`where`). Circle uses the gate, circle
again picks Sandover (a press the gate didn't take is made again, as its state
shows). In Sandover he runs, and the game saves to the first slot
(`auto-save-command 'save`, as a checkpoint does). A second boot then loads the
save from the title (start, Load Game, the first slot) and checks that Jak
stands in Sandover.

The training course isn't played: the user decided against scripting
platforming, boss fights and long routes by pad (it took 6 of `vita:play`'s 15
minutes and failed at the precursor door when the machine was loaded). Checks
use continue-point jumps, the command channel and short inputs instead.

It fails when a step doesn't happen, on OpenGL errors, on a call without native
code or a heap overrun in the log, or when a phase (title, menu, intro, Geyser
Rock, the warp, Sandover) is silent in the sound mixer's output
(`--audio-dump`). Output in `out/vita/play/`: a screenshot of Vita3K's window at
each step (`NN-<step>.png`, `vita3k-run.sh --screenshot-trigger`), `play.wav`
and `play.events.txt` (the sounds started), and each boot's logs in `vita3k/`
and `vita3k-restore/`.

### The flut flut and the bosses

```sh
mise run vita:mechanics                     # flutflut, klaww, dark-eco-plant, gol-and-maia
mise run vita:mechanics flutflut --display
```

`vita:mechanics` (`vita/scripts/vita-mechanics.py`) runs what the jumps of
`vita:suite` only load, one Vita3K run each, without the display (paced at 60
frames a second with `--headless-fps 60`) unless `--display`. The fights aren't
played by pad. `flutflut` starts `snow-flut-flut`, completes beach-flutflut as a
cell pickup does and closes village3-button's first stage (the bird waits for
both), puts Jak by the bird (`poke` on his root's position), presses circle as
the game asks, checks that he rides it (`target-flut-*`) and that the stick
moves him. The bosses are started and run with Jak kept from harm (invulnerable,
health kept full), which runs their code on the Vita: `klaww` (`ogre-start`)
puts Jak on the middle isle in front of Klaww (the trail there is platforming)
and passes when Klaww throws his first barrage (`ogreboss-stage1`);
`dark-eco-plant` (`jungle-tower`) puts Jak in the plant's room under the tower
and passes when it goes for him (`plant-boss-attack`, `-spawn` or `-eat`);
`gol-and-maia` (`finalboss-fight`) gives the robot's blue stage its hits the way
`robotboss-handler` counts them (`hits-to-go` to 0, `took-hit` set) and passes
at the stage's dark eco bomb (`robotboss-blue-dark-bomb`). Each check fails on
the game's errors as `vita:suite` does. Output in `out/vita/mechanics/<check>/`.
`vita:replay-check` at the bosses' continue points compares their first minute
with the desktop's frame by frame.

## Jak 2

```sh
mise run desktop:extract jak2 ~/Games/jak2.iso   # iso_data/jak2, out/jak2 (about 3 minutes)
mise run desktop:goal2c-suite --game jak2         # translate, build, compare (about 12 minutes)
mise run vita:runtime --game jak2                 # out/build/Release-vita-jak2/game/opengoal.vpk
export OG_VITA3K_STATE=$VITA3K_HOME/home-jak2     # a Vita3K state of its own (a clone of home-runtime)
mise run vita:data --game jak2                    # out/jak2's bundle, 5 GB, beside Jak 1's
mise run vita:boot --game jak2                    # to the title, with the display
mise run vita:boot --game jak2 --place ctysluma-start --audio --walk   # Haven City
mise run vita:suite --game jak2 [--display]       # every suite place in one Vita3K run
mise run vita:play --game jak2                    # New Game, the intro, the prison, a save, its load
mise run vita:walk --game jak2                    # a frame of every level next to the desktop's
python3 vita/scripts/vita-jumps.py                # every suite place, one boot each, no display
```

Jak 2 goes through the same steps as Jak 1, with `--game jak2` (default `jak1`)
on `goal2c-mixed.py`, `vita-goal2c.py`, `vita-data.py`, `vita-boot.py`,
`vita-replay.py` and their mise tasks. What differs:

- goal2c: a Jak 2 symbol's address is odd and its value is the word before it
  (klink's `LINK_SYM_NO_OFFSET_FLAG`), so loads and stores of a symbol's value
  go to `symbol - 1` (`FileState::sym_value_offset`). Jak 2's strings have bytes
  outside ASCII (the game's font encoding); comments escape them as `\xNN`.
  `bounding-box`, `geometry` and `pckernel-common` join res-h and level-h among
  the objects translated during `(mi)`, and Jak 2 builds `pckernel-h`,
  `pckernel-common` and `pc-debug-common` from Jak 1's sources. All 840 objects
  translate (17638 functions, plus the kernel's 8 asm functions as the native
  kernel), and every object goalc writes is the game's.
- A function that returns nothing (`none`) returns, in goalc's code, whatever
  its last instruction left in the return register, and callers use it:
  `enemy-method-77` of the metalmonk takes `metalmonk-method-179`'s matrix
  (`quaternion->matrix`'s result, still in `x0`) as a vector. goal2c used to
  return 0 there (a crash at `atoll-start`). Now the C and the IR keep a copy of
  the return register (`g2c_x0`, `%x0`): the first argument at entry, and each
  value the register allocator put in that register when it's written. Jak 1 is
  unchanged by it (its suite passes).
- Mixed mode (`game/goal2c/goal2c_jak1.cpp`): the game's `Layout` (symbols, the
  kernel's process fields, process-drawable, joint-control, game-info,
  `*display*`'s frames, the merc packet) and Jak 2's kernel hooks (`klink`,
  `kboot`). Jak 2 has lambdas of 12 bytes, patched with a single `b` to their C
  entry (GOAL code and the entry zone are both in GOAL memory's executable view,
  less than 128 MB apart).
- Three changes to Jak 2's GOAL sources, for the translated code and neutral for
  the game: `PROCESS_STACK_SIZE` goes from `#x4000` to `#x6000` as in Jak 1's PC
  port (temporary threads are made that far below the top of the stack they run
  on, and a trans hook's C frames overwrote its own `cpu-thread`),
  `pc-draw-bones` zeroes its 40 blend shape weights as Jak 1's `draw-bones`, and
  `mammoth-update-ik` sets its query's `ignore-pat` before it fills the collide
  cache for the first leg (the other legs got the probe's from the leg before;
  the first read old stack, which differs between goalc's and C's frames, and
  moved a foot 4 cm at `nest-start`).
- The masked DMA hash also zeroes the `w` of `(S, T, 1.0, w)` vectors in Jak 2's
  pc-port camera packet (`add-pc-camera-data` leaves 6 of its 25 qwords as the
  buffer held them) and in `texture-anim`'s pc-port packets.
- The suite (`JAK2_SUITE_PLACES` in `goal2c-mixed.py`): a jump to the `-start`
  continue point of every level on the disc (52), `intro-start` without input
  for 120 s, `title-start` (the route opens the title's menu), and
  `ctysluma-start`, `sewer-start`, `castle-start` with `-debug`: 57 checks. Left
  out: `demo-start` (the jump leaves ctywide's `traffic-manager` alive after its
  level is gone, and the kernel runs its trans hook in freed memory: goalc's
  code survives it by luck).
- Deterministic runs zero each sent frame's DMA buffers only as far as any frame
  filled them: Jak 2's map (`bigmap`) loads the world map and the
  `progress-minimap` texture page into the end of frame 0's `global-buf`, and
  zeroing all of it erased them (goalc's code died at `title-start` too). The
  camera packet's fog `w`, which the game doesn't set, is masked in the hash. No
  mechanics or recorded play yet: `GOAL2C_PROGRESS` is Jak 1's.
- Finding what differs: `--bisect` finds the object, and
  `--mixed-env GOAL2C_OBJ_GOAL=...` or `GOAL2C_FN_GOAL=...` runs mixed mode with
  chosen objects or functions kept in goalc's code.
  `GOAL2C_MEM_DUMP=<frame>:<start>: <size>` dumps GOAL memory at a frame (start
  past the first, unmapped page) and `GOAL2C_MEM_DUMP_SYMS=<symbol>,...` logs
  those symbols' values with it, to tell what the differing words are.

The Vita runtime builds one game per VPK, since the two games' translated files
share names: CMake's `OG_VITA_GAME` (`jak1` or `jak2`, preset
`Release-vita-jak2`, title `OGVT00020`). Jak 2's kernel makes its C functions'
function objects through `GOAL_C_FN` as Jak 1's does, links native code in
`klink`, and the native kernel (`vita_kernel.cpp`) follows Jak 2's process
fields and symbols. Its bundle sits beside Jak 1's in `ux0:data/opengoal`
(`out/jak2/`), its command line is `args-jak2.txt` and its log `log/jak2.log`.
The command channel (`vita_commands.cpp`) works for both games, all but its
`levels` and `cells` commands, so `vita:boot --game jak2 --place <point>` starts
play at a continue point with the display. `--audio` dumps the sound mixer's
output and fails if it's silent once the place is reached; `--walk` holds the
Vita's left stick up for two seconds through the controls' mapping (`ctrl`) and
fails unless the player moved. `vita-jumps.py` still boots once per place
without a display, in deterministic mode with `GOAL2C_JUMP`, and plays the pad
route there as the desktop suite does. `OG_VITA_BAD_CALL_WATCH=<symbol>,...` in
`env.txt` logs those symbols' values, and the methods that are 0 of those that
hold a type, at the first call to a function object at address 0.

What Jak 2 needed on the Vita, besides Jak 1's runtime:

- GOAL code runs only on the game's thread. The renderer's thread used to call
  Jak 2's VIF interrupt handler, which on the Vita ran on GOAL's kernel stack
  over the game thread's frames (calls to address 0 everywhere). The Vita skips
  that callback (`vif1-handler` does nothing without the debug segment), and
  `vita_kernel::call_goal` refuses GOAL code from another thread.
- Memory. The title loads four levels (title, ctywide, lwidea, ctysluma), and
  the GPU data that doesn't fit in video memory used to go to newlib's heap,
  between the loader's short-lived blocks: 100 MB were free in pieces under 1
  MB, and each frame's re-made textures waited seconds for memory. Jak 2's build
  gives 64 MB of the heap to vitaGL's main memory pool instead (heap 216 MB,
  pool 72 MB), frees each level's texture pixels once they're uploaded (lwidea
  alone has 37 MB; only Jak 1's CPU sky blend reads them later) and the common
  level's once the texture animator has read them (12 MB), and its debug and
  texture-upload DirectRenderers use small batches. For both games the loader
  reads a level's other tie and tfrag levels of detail and its collision mesh
  one tree at a time and drops them (`tfrag3::Level::load_tie_geo` and co.), so
  a big level's peak isn't all of them at once.
- Integer vertex attributes: the texture animator, the full-screen texture draw
  and the slow-time effect give a 32-bit vertex index, which the Vita doesn't
  have; on the Vita they read its low byte (`// u8` on the shader input).
  `hfrag.vert`'s 32-bit index is still to do (its levels are untried).
- The glow renderer's depth blit is skipped (vitaGL blits color only), so every
  glow shows, unoccluded. Without the probes the Vita also skipped making the
  glows' own quads, and drew from records no frame had written: Jak 2's glows
  bound textures read from garbage addresses (thousands of invalid reads a
  second in Vita3K's log once the heap's layout changed). They're made and
  uploaded each frame now.
- The level jump's entry zone (`GOAL2C_JUMP`) was at `0x4e00000`, past the
  Vita's 64 MB of GOAL memory; on the Vita it's between the global heap and the
  kernel stack.
- Big trees. vitaGL needs each buffer in one piece of memory, and strip's shrub
  tree (30 MB of vertices) and atoll's (19 MB) don't find one once the levels'
  textures are in. On the Vita the loader cuts each shrub tree into pieces of at
  most 4 MB, where no strip uses vertices on both sides, and the Shrub renderer
  keeps a vertex array per piece and an index list made once at load (each
  draw's strips sorted by piece, with the piece's own indices; shrubs have no
  culling). Their CPU vertices are dropped once uploaded. Tie and tfrag trees
  are cut the same way (Klaww's tie tree is 24 MB, maincave's tfrag tree 8.6
  MB), but they keep their culling: each draw becomes one draw per piece it
  uses, with its visibility groups split the same way (`split_tie_tree`,
  `split_tfrag_tree` in `LoaderStages.cpp`; tie's wind draws too), so the index
  list made each frame from what's in view is unchanged, and Tie3 and TFragment
  bind the piece's vertex array before each draw. When vitaGL has no memory for
  a buffer anyway, the loader sees it (`og_vitagl_failed_allocations`, counted
  by `vita/patches/vitagl-alloc-failures.patch`'s hook), deletes the buffer and
  keeps 0 as its name, and Tie3, Shrub and TFragment skip that tree or piece:
  the level plays without it instead of the GPU reading address 0. On the Vita
  the renderers draw from index lists made on the CPU (no multi-draw), so the
  trees' static index buffers aren't uploaded there.
- Many levels in one run. After a dozen level loads newlib's heap had 60 MB free
  but no block over 10 to 27 MB, and the next big vector failed
  (`std::bad_alloc`). On the Vita the loader now makes no big block for a tree:
  shrub and tie vertices are unpacked 1 MB at a time into their GPU buffers
  (`ShrubTree::unpack_range`, `TieTree::unpack_range`, checked against
  `unpack()` in `test/test_tfrag3_unpack.cpp`), and the levels of detail and
  collision mesh it drops are read past without being stored
  (`Serializer::set_skipping`). That took `vita:suite --game jak2 --display`
  from 47 of 53 places in one Vita3K run to 50 or 51: what was left was
  fragmentation, levels coming and going among newlib's small long-lived blocks,
  as in Jak 1's long sessions. So Jak 2 has Jak 1's level heap too (60 MB of its
  216; newlib keeps 156), and for both games the renderer's thread puts a
  level's draw setup there as well (`vita::LevelAllocations` around Tie3's,
  Shrub's and TFragment's loads: index lists that live as long as the level).
  Two fixes took the baseline down: the font banks' tries, all four games' built
  at startup, took about 20 MB in nodes of 1 KB (a node now keeps only the
  children it has, `common/util/Trie.h`), and the global profiler's ring of
  65536 events took 9.5 MB (256 on the Vita, which has no debug GUI to turn it
  on). Now every suite place passes in one run with the display.
- `vita:suite --game jak2` starts its first place from the title. A jump while
  the title's intro scene (`title-disk-intro`) plays kills the title level under
  the scene, whose cleanup then calls that level's freed code (`call to #x0`)
  and sends the game back to the title. So the suite stops the scene first
  (`call kill-by-type scene-player *active-pool*` on the command channel), and
  for Jak 2 also waits until no level is loading (`level-get-with-status`): Jak
  2 links a DGO's code before it sets `loading-level`, which `start`'s busy
  check reads. The deterministic jump (`GOAL2C_JUMP`) stops the scene the same
  way now: on the desktop with a window it jumped into the title's freed code at
  most places.
- In deterministic mode the EE waits for each IOP command to finish (`RpcBusy`),
  and makes no vsync meanwhile; Jak 2's IOP fades the music out only on vsyncs,
  and its "unload music" waited for the fade: deterministic runs hung there at 5
  of 52 places. In deterministic mode there's no fade now.

`vita:play --game jak2` (`vita-play-jak2.py`) plays a new game as `vita:play`
does Jak 1's: the title's menu once it takes input (title-control's `wait`, then
the menu process's `idle`), New Game, the first file (the game makes its save
there), the intro's four scenes into the prison, the notice about the save icon
closed with x, the left stick (walking 6 m) and x (a jump) in the prison, a save
through `auto-save-user` (the pause menu's save), and on a second boot Load Game
and the first file, back into the prison. It fails on a step that doesn't
happen, a silent phase, OpenGL errors, calls to code that isn't there, or
invalid accesses in Vita3K's log. Jak 2 reads the left stick through the Vita's
controls (`ctrl` on the command channel); in the prison ahead of Jak is a pit,
so he walks back.

`vita:walk --game jak2` and `vita:frame --game jak2` draw a frame of a Jak 2
place as Jak 1's do (`out/vita/walk-jak2/`, `out/vita/frame/jak2/`), one place
per level of the desktop suite (`prison-start` for the prison: a jump from
`game-start` runs during the title's scene). The renderers alone (the Vita's
frame against its own capture drawn on the desktop) are 21.7 to 43.7 dB, median
32.5; what's left is mostly glows, which the Vita draws through walls (no depth
texture for their probes; [ROADMAP](ROADMAP.md) Next).

## Jak 3

```sh
mise run desktop:extract jak3 ~/Games/jak3.iso   # iso_data/jak3, out/jak3
python3 vita/scripts/goal2c-mixed.py --game jak3 --objs kernel engine levels pc --steps translate lib
python3 vita/scripts/goal2c-mixed.py --game jak3 --steps check --jump wasall-start
mise run vita:runtime --game jak3                 # out/build/Release-vita-jak3/game/opengoal.vpk
export OG_VITA3K_STATE=$VITA3K_HOME/home-jak3     # a Vita3K state of its own (a clone of home-runtime)
mise run vita:data --game jak3                    # out/jak3's bundle, 5.3 GB
mise run vita:boot --game jak3 --place wasall-start --audio --walk   # the desert by Spargus
mise run vita:suite --game jak3                   # every suite place in one Vita3K run
mise run vita:suite --game jak3 --display         # the same with the display
mise run vita:suite --game jak3 --tasks           # the story's tasks, each with its progress
mise run vita:play --game jak3                    # New Game to the arena, save, load
mise run vita:walk --game jak3 --places wasall-start,ctysluma-start   # frames next to the desktop's
```

Jak 3 goes through the same steps as Jak 2, with `--game jak3`. What differs:

- goal2c: Jak 3's code objects are version 5 in `all_objs.json` (Jak 1 and 2's
  are 3), and it lists sources it doesn't build (`dir-tpages`, `volcanox`). All
  1033 objects translate (22572 functions, plus the kernel's 8 asm functions).
  Nine more objects are translated during `(mi)` (`matrix-h`, `matrix`,
  `matrix-compose`, `quaternion`, `art-h`, `collide-cache-h`,
  `sparticle-launcher-h`, `nav-mesh-h`, `spatial-hash-h`): later files change
  what their macros expand to. For the Vita, `vita-goal2c.py --game jak3` writes
  the LLVM IR of 1034 objects.
- Mixed mode: Jak 3's process has `prev-state` before `next-state`, its
  `*dram-stack*` is 64 kB with processes on its top 32 kB, and its fake
  scratchpad is 128 kB with the stack at its end (a temporary thread's
  `cpu-thread` 32 kB below it); `get-continue-by-name` is method 19. Symbols,
  types and the rest of the kernel are Jak 2's. `pc-draw-bones` zeroes its blend
  shape weights, as Jak 1's and 2's do.
- Deterministic runs: Jak 3's overlord queues a sound bank load, or an animation
  chunk (STR), behind a DGO load that waits for the EE to link its last object,
  so `RpcBusy` can't wait for every RPC to finish. It waits until every RPC the
  EE made is done, or the IOP has stood still for 20 ms waiting for the EE
  (`g_iop_stuck_token` in `game/overlord/jak3/iso.cpp`); then the answer is the
  same in every run. VAG streams and music are off there: their buffers fill and
  empty in real time, and a queued dialogue stream held the pages an animation
  chunk waited for. C++ functions and mips2c functions that GOAL calls leave
  host pointers on the GOAL stack, which Jak 3 code reads: a wrapper zeroes what
  they leave on the shared stacks, mips2c stacks and register contexts start
  zeroed, and threads that start get their dead stack zeroed
  (`GOAL2C_SCRUB_STACK`). The register context matters: mips2c's
  `ExecutionContext` lives on the GOAL stack with only its argument registers
  set, and `sp-init-fields!` mixes `vf2.w` into the random generator before it
  writes `vf2`, so random particle sizes came from dead stack.
  `GOAL2C_SCRUB_BYTE=<n>` fills with another byte, to find code that reads dead
  stack. The reference run uses the native kernel too (`--native-reference`, on
  for Jak 3): goalc's kernel and the native one leave different stack garbage
  that Jak 3's code reads.
- The suite (`JAK3_SUITE_PLACES`): every `-start` continue point of
  `level-info.gc` but the test levels, the desert's connectors and the `-pre-`
  and `-test-` variants, and bikearena, which isn't on the disc (90), the
  opening without input, and three places with `-debug` (94 checks). All of them
  pass. Two fixes besides the register contexts: `flitter-spawner` spawns its
  flitters with an uninitialized position and rotation, which their roots kept
  (set now, `og:preserve-this`, as Jak 2's mammoth), and the state fingerprint
  hashes a root's floats as they are: a float's bits can equal a C entry's
  address, which the fingerprint otherwise hashes as the goalc function it
  replaced.
- The Vita runtime: preset `Release-vita-jak3` (`OGVT00030`, "OpenGOAL Jak 3"),
  `args-jak3.txt` and `log/jak3.log`, Jak 2's heap and vitaGL pool sizes, the
  level heap included (since the M4 merge; before it, Jak 3's newlib heap had
  all 216 MB). Jak 3's renderer made 8 DirectRenderers with batches of 0x8000
  triangles (6 MB each, as much again in vitaGL); on the Vita they're as small
  as Jak 2's. hfrag (the desert's height fields) frees its vertices once they're
  uploaded (16 MB in the desert), and its 32-bit vertex index goes up as a
  float, which `hfrag.vert`'s VITA path splits with float math: the Vita has
  neither 32-bit integer attributes nor integer division in shaders, and the
  vertex program that failed to compile crashed the first hfrag draw.
- `vita:suite --game jak3` starts play at the desktop suite's places: Jak 3's
  `level-status?` (level-group method 26, with `'ignore-borrow`) answers `#f`
  for a level whose borrowed city levels aren't all in, so the suite also
  accepts a level that `level-get` finds and the game entered, a level that
  isn't physical (desrally) with the player in one the place wants, and a player
  in a level loaded under another name (desert for desert-game). Before each
  start it also stops a `resetter`: a task that failed at the place before (the
  nest's hover run) otherwise sends the player back to its continue point.
- `vita-play-jak3.py` plays a New Game as a player would, with pad input through
  the command channel: on a first boot the title plays the intro's scenes
  (`pre-intro-start`) before "Press Start", which triangle skips; then start,
  New Game, the first file, and the intro's scenes until Jak stands in the arena
  (`wasstada`), the first place the player moves him. There it walks him with
  the left stick and jumps, saves with `auto-save-user`, and loads the save from
  a second boot (start, Load Game, the first file). It fails on a silent phase,
  OpenGL errors or invalid accesses in Vita3K's log. Output in
  `out/vita/play-jak3/`. Without the glow renderer fix (glows drawn from this
  frame's records) the intro's scenes read textures at garbage addresses.
- Without the display the suite runs Jak 3 at 60 frames a second
  (`--headless-fps 60` in `args-jak3.txt`, written by `vita-suite.py` and
  `vita-boot.py --no-display`; `vita-suite.py --headless-fps 0` runs it
  unpaced). Unpaced runs used to stall level loads: nothing gave the IOP its
  vblank without a display, and Jak 3's overlord feeds its VAG streams from its
  vblank thread, so a music stream's first page was never taken and the ISO
  queue picked that stream (priority 5, read rate not known yet) over every DGO
  and sound bank load. Each unpaced frame now signals the vblank
  (`game/graphics/gfx.cpp`). With the display every frame's vsync does, however
  slow the frame, so a Vita can't stall this way. `OG_ISO_TRACE=1` in `env.txt`
  logs the ISO queue once a second (what a stalled load waits behind).
- Memory with the display. Jak 3's levels hold more GPU data than Jak 2's: the
  rail levels' tie trees were 45 and 30 MB of vertices (each instance's vertices
  apart), and three of them load together. What took
  `vita:suite --game jak3 --display` from 72 of 90 places to 90 of 90 in one
  session (ROADMAP, measurements):
  - Tie vertices go to the GPU in 20 bytes, not 32 (`tfrag3::TieGpuVertex`,
    every game): s and t in 16 bits (a tie's are integers over 4096 on the PS2,
    exact), the time of day color's index and, in its top 2 bits, the envmap
    tint's index in the tree's 4 tints (uniforms `tint0` to `tint3` in
    `etie.vert`), and the normal's direction octahedral in 2 bytes. The shaders
    scale s and t back (`tex_scale`, 1 for tfrag's floats). The rail trees are
    28 and 19 MB now. The loader warns if a level ever breaks those assumptions
    (checked over the three games' levels).
  - hfrag (the desert's height field, also wasintro's) loads in pieces as the
    GPU takes them (`Hfragment::vita_vertex_pieces`, not one 16 MB vector), and
    goes to the GPU in pieces of runs of its corners (`split_hfrag`, each
    corner's indices rebased on its piece), not one 12 MB vertex buffer and a 5
    MB index buffer: those found no block late in a session (the 16 MB vector
    failed at pre-intro-start, the 12 MB buffer made Vita3K crash at
    wasall-start).
  - TFragment's debug triangles get storage only when drawn (about 40 of those
    renderers held 336 KB each in vitaGL's main memory pool), and the particles'
    per-flush storage is a power of two at least the flush's size, not the
    batch's 3.2 MB: vitaGL keeps the last 4 frames' storage, so that was 16 MB
    of its pool.
  - vitaGL has a pool of 24 MB of physically contiguous memory for Jak 3
    (`kPhycontPool`, `vita_display.cpp`): the Vita gives an app 26 MB of it
    apart from main memory, and vitaGL places GPU data there after video memory
    and its main memory pool, before newlib's heap. Jak 1 and 2 keep 2 MB.
  - The loader's stages, on the render thread, allocate in the level heap
    (`vita::LevelAllocations` around them in `Loader::update`): a tie tree's
    index list and the index of its pieces live as long as the level.
    `TieTree::unpack_indices` sizes its list up front (growing it by doubling
    wanted 12 MB at once for a 4 MB list), and `split_tie_tree` cuts a tree into
    pieces in place when every strip ends in a restart (no second list).
  - hfrag's vertices go to the GPU without their pad (12 bytes, not 16:
    `kHfragGpuVertexBytes`).
  - Tie3's per-frame index list is drawn from where Tie3 made it
    (`og_vita_buffer_data_borrowed`, `vitagl_compat.h`), not from a copy in
    newlib's heap (8 MB for a rail tree).
  - The loader logs each level's merc data and its tie trees of 4 MB or more;
    the heartbeat's level heap line names the biggest allocation that didn't fit
    and its caller; `largest free block` is newlib's on every thread.
- `vita:suite --game jak3 --tasks` starts the story's 61 tasks that have a play
  continue point (`game-task.gc`, arena-training-1 to desert-final-boss) with
  the game's progress up to each: before the start it sends
  `call play-task <task> 'debug 'play`, as the debug menu's play does (game-info
  reset, the task's `game-task-node`s up to its play node closed), then starts
  the continue point that returns. On the desktop, `GOAL2C_PROGRESS=<task>` does
  the same before `GOAL2C_JUMP`'s start. A place that fails ends its Vita3K
  session. The player is stopped first (`call stop 'play`): `play-task` changes
  the levels the game wants, and the desert beast battle's turret left the
  player running `target-turret`'s code after its level was gone. Without task
  names it leaves out factory-assault, whose progress overruns the `faccar`
  level heap on the desktop too (name it to run it anyway).
- On every game the Vita no longer compiles the shaders no renderer uses and
  libshacccg rejects (`direct_basic_textured_multi_unit`, `direct2`,
  `sprite_3d`, `collision`): their compile failed at every start.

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
- `OG_VITA3K_LLDB=1` runs Vita3K under lldb, which prints every thread's
  backtrace into `stdout.txt` when Vita3K crashes (macOS rate-limits its crash
  reports). lldb lets through the memory faults Vita3K handles itself and stops
  on the `SIGTRAP` Vita3K raises for one it can't.
- `OG_VITA3K_STATE` names another state folder instead of `$VITA3K_HOME/home`,
  so two runs at once don't share Vita3K's log and memory card. The game
  runtime's tasks use `$VITA3K_HOME/home-runtime`.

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

`--capture` takes a capture made elsewhere, of any game, instead of making one:
the game runtime's own (`vita:frame`'s `vita.fcap`) or a desktop one. The
reference is then the capture drawn with all its levels (`desktop-all.png`);
output is in `out/vita/replay/[<game>/]capture-<the capture's folder>/`:

```sh
mise run vita:replay --game jak2 --capture out/vita/frame/jak2/oracle-start-1600/vita.fcap --only sprite
```

`render-replay` takes the same `--only`, and `--no-multidraw` (the Vita's mode:
one draw per background draw, from an index list made each frame).
`render-replay --memory out/jak1/fr3/village1.fr3` prints what a level holds
once loaded, by kind (textures with mipmaps and as DXT, tie by level of detail).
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

vitaGL is built with patches (`vita/patches/`, applied by `apply.sh`): one keeps
a framebuffer's depth when another framebuffer is drawn to in between (sce_gxm
drops depth at the end of a scene, and the ocean, sky and eyes render to
textures mid-frame); one makes vitaGL's shader cache keep a shader's uniform
blocks (merc's bones), so the cache can be on; one skips copies into allocations
that failed (`glBufferData`, a compressed texture's grown mip chain) and reports
each failed allocation to the runtime (`og_vitagl_alloc_failed`). The patches'
hash is in the patch step's command, so a new patch rebuilds vitaGL.

`vitagl_compat` also deletes only GL names it made and hasn't deleted (vitaGL's
names are pointers, and the loader deletes some twice), keeps element buffers
uploaded each frame in main memory and draws them as client indices (vitaGL
would allocate each upload anew), and turns what vitaGL lacks into no-ops
instead of GL errors: debug output, `GL_TEXTURE_MAX_LEVEL`, depth textures (the
glow sprites' depth probes) and 10-bit normals (etie's). Building `Release-vita`
with `-DOG_VITAGL_LOG_ERRORS=ON` makes vitaGL log its errors in Vita3K's log.
sce_gxm has no constant blend color, so blends with one use the nearest factors
it has (exact when the constant is 0 or 1).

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
[vitacompanion](https://github.com/devnoname120/vitacompanion) 1.11 or later
(its user plugin under `*main` and its kernel plugin under `*KERNEL` in
`ur0:tai/config.txt`; FTP on 1337, commands on 1338). The apps write their logs
to `ux0:data/opengoal/`. `mise run vita:hw` (`vita/tools/vita-hw.py`) drives a
Vita with vitacompanion from this machine, so agents can test on hardware
unattended: set `VITA_IP`, then `vita:hw install <vpk>` (unpacks it, uploads the
folder and promotes it; install one app at a time),
`vita:hw put-dir <dir> ux0:data/opengoal` (skips files already there, retries
dropped connections), `vita:hw progress <dir> ux0:data/opengoal`,
`vita:hw run <TITLEID> <ux0:log> --until <text>` (launches, waits, fetches the
log, quits the app), `vita:hw get`, `rm` (folders too) and
`cmd '<vitacompanion command>'` (input, waits). The apps are unsafe homebrew
(`vita_create_self ... UNSAFE`), which the spikes need for the kernel memory
calls. A real Vita differs from Vita3K in ways the roadmap's
[On a Vita Slim](ROADMAP.md#on-a-vita-slim) lists: the app's own code counts
against its memory, system calls from a stack outside the thread's bounds kill
it, and a GPU fault hangs the console until a hard reset.

The bench (`bench.vpk`, "OpenGOAL bench") sets the CPU to 444 MHz, shows nothing
on screen and exits by itself after a minute or less; its results are in
`ux0:data/opengoal/bench.log`. Its timing table has a column for each variant:
C, LLVM, LLVM narrowed and LLVM with typed calls, the last two against LLVM.
`spike.vpk` and `spike_ext.vpk` also exit by themselves and write `spike.log`
and `spike_ext.log` there.

The replay app (`replay.vpk`, "OpenGOAL replay") needs `libshacccg.suprx` in
`ur0:data/` (ShaRKF00D puts it there) and what `vita:replay` stages, from
`out/vita/replay/training-start-1400/` and `out/jak1/fr3/`:
`ux0:data/opengoal/replay/capture.fcap`, `ux0:data/opengoal/replay/levels.txt`,
and `GAME.fr3` and `training.fr3` in `ux0:data/opengoal/out/jak1/fr3/`. It
compiles the shaders (a minute or so), draws the frame for 20 s and exits; its
log is `ux0:data/opengoal/replay.log` (frames drawn in 20 s), and a screenshot
(PS + START) compares with `desktop.png` through `vita/scripts/image-diff.py`.

The game runtime (`opengoal.vpk`, "OpenGOAL", `OGVT00010`) reads its data from
`ux0:data/opengoal`: write the bundle to a folder with
`mise run vita:data --dest <dir>` (1.35 GB, from the same build as the VPK) and
copy that folder's contents there, and `libshacccg.suprx` into `ur0:data/`. It
boots Jak 1 to the title screen with the display and sound; start, New Game and
a slot start the game, and the Vita's controls play it
([Audio, input and saves](#audio-input-and-saves)). Commands go to
`ux0:data/opengoal/cmd/in.txt` (the runtime deletes it once read), answers to
`cmd/out.txt`. Its logs are `ux0:data/opengoal/log/jak1.log` and `boot.log`.

Every 300 game frames the runtime logs a `[perf]` line to `jak1.log`: the game
thread's time per frame outside its waits for the display (`goal`: GOAL code and
the C kernel it calls), those waits, the render thread's time per drawn frame
(`render`, and `swap`), the audio mixer's time per 10.7 ms buffer and its share
of a core, and the frames vitaGL's display queue handed to the display (`shown`,
the GPU finished them: what the screen showed, where `fps` counts game frames)
with each one's time from `vglSwapBuffers` to then (`submit to shown`).
`OG_VITA_PERF=<frames>` in `env.txt` changes the interval (0 turns it off). To
compare two builds on the same work, give both this `env.txt` and
`vita/scripts/goal2c-route.txt` as `ux0:data/opengoal/replay.txt`: the game
plays deterministically, jumps to Sandover 10 s after Jak appears, and plays the
pad script:

```text
GOAL2C_FINGERPRINT=1
GOAL2C_REPLAY=ux0:data/opengoal/replay.txt
GOAL2C_FLUSH_DENORMALS=1
GOAL2C_JUMP=village1-hut
OG_VITA_PERF=300
```

Run it once with each build (install one VPK, run about two minutes, copy
`log/jak1.log` off, install the other, run again) and compare the `[perf]`
lines. Builds of the M3 tree, 64-bit calls and registers against narrowed and
typed, are `opengoal-jak1-n0t0.vpk` and `opengoal-jak1-default.vpk` in
`~/.cache/jak-vita-port/m3int/` (that typed build passes every pointer-like
argument in 32 bits, which loses handles' pids; fine for timing). Today's
default is `~/.cache/jak-vita-port/cleanup/opengoal-jak1-default.vpk`; one data
bundle serves all three.
