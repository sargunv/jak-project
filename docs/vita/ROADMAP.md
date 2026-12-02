# Vita roadmap

What works, what's measured, and what's left before Jak 1 is playable on a PS
Vita. The plan and its phases are in
[issue #3](https://github.com/sargunv/jak-project/issues/3). Jak 2 and Jak 3
come after Jak 1; both have started (their own items below).

## Status

- **On a real Vita (Slim, 3.65 Ensō), Jak 1 boots, plays its title (about 51
  frames shown per second) and loads village1, then the GPU crashes on
  village1's first frames.** The crash hangs the console until a hard reset. It
  doesn't happen in Vita3K. The first item under Next is this crash; the
  hardware setup and what's been ruled out are in
  [On a Vita Slim](#on-a-vita-slim). The M5 milestone (render fixes, backend
  hardening, Jak 3's display) was stopped partway, see Next.
- VitaSDK, its libraries and Vita3K install from pinned versions with
  `mise run vita:setup`, on macOS.
- A hello world VPK builds, runs in Vita3K and draws with vitaGL. A mise task
  runs any VPK in Vita3K without a human and saves its logs and screenshots.
- The phase 0 memory and executable memory spikes run in Vita3K. Their results
  below are provisional until they run on a Vita.
- The desktop reference builds natively on an Apple Silicon Mac (arm64),
  `goalc-test` passes there (1740 tests with CI's filter, the 42 goal2c and 6
  index lowering ones included), and Jak 1's data builds from an ISO.
  `mise run desktop:smoke` boots Jak 1 without a display and starts play at a
  continue point in each of 13 levels, unattended.
- goal2c, jak-vita's GOAL to C backend, is in goalc. On the desktop, every Jak 1
  function runs translated in mixed mode (10025 functions) except the kernel's 8
  asm functions, which run as a native kernel in C++ instead, the design the
  Vita's ARMv7 kernel uses. `mise run desktop:goal2c-suite` passes: every
  frame's DMA chain and game state match goalc's code and goalc's kernel for a
  minute after a jump to each level, and over 3 minutes of recorded play from
  boot. Every object loads in some check now: `demo-start` loads the demo level
  (`demo-obs`), and `intro-start` without pad input plays the opening cutscene,
  which loads the intro level (`evilbro`, all 11 functions with `-debug`).
- The backend is goal2c's LLVM IR (the user's decision, ahead of hardware
  numbers). Mixed mode and the suite build the game from the IR by default; the
  C is still written from the same walk and builds with `--c`. The phase 0 bench
  builds both routes into one VPK, links clang's objects with VitaSDK, and runs
  in Vita3K with both agreeing. LLVM's code is 43% smaller over math.gc,
  vector.gc and res.gc. Speed on a Vita is still to measure.
- Phase 2 is in goal2c's LLVM IR, and `vita:runtime` builds both games with it:
  GOAL registers in 32 bits where that's exact (Jak 1: 834k of 916k), and a
  typed calling convention that passes pointer-like arguments and returns and
  floats in 32 bits. A pointer-like argument stays 64-bit where it has to for
  the same results: GOAL code passes handles through pointer parameters (Next
  8). Jak 1: 5592 functions with a typed entry; 3149 pointer-like parameters and
  12820 call arguments stay 64-bit; the VPK is 12.54 MB (12.70 with all
  pointer-like arguments 64-bit). Measured with every pointer-like argument in
  32 bits (6465 typed entries, 39k of 78k call sites; 10000 in Jak 2), the
  runtime's ARMv7 code is 9.1% smaller, 26 per-frame functions have 17% fewer
  instructions and 32% fewer stack accesses; that build lost handles' pids. The
  Vita reaches all 74 continue points (`vita:suite`), plays from boot
  (`vita:play`), and matches the desktop's game state and DMA chain frame for
  frame (`vita:replay-check` at training-start, village1-hut and
  finalboss-fight, 4203 frames each). The runtime logs per-frame CPU time
  (`[perf]` lines). Speed on a Vita is still to measure: two VPKs and the steps
  are ready.
- Jak 1 runs on the Vita runtime in Vita3K. Without a display it boots to the
  title screen in about 5 s and, through the command channel, starts play at
  each of the 74 continue points on the disc with Jak in the level
  (`mise run vita:suite`). All of its GOAL code is native: goal2c's LLVM IR for
  518 objects, 10076 functions and their top levels, built by clang for the
  Cortex-A9 (the C still builds with `--c`), and the kernel's 8 asm functions
  written for ARMv7. Desktop pad scripts replay there frame for frame: the game
  state and DMA chain hash the same as the desktop's in every frame
  (`mise run vita:replay-check`), once both flush denormals and the desktop's
  mips2c code doesn't fuse multiply-adds. Its sound plays through `sceAudioOut`
  (the title's music and effects match the desktop's), pad input moves Jak, and
  a save made in the game, and the settings, survive a restart and load
  (`mise run vita:platform`, below).
- The renderer builds for the Vita on vitaGL (`replay.vpk`). The desktop game
  saves frame captures, and `render-replay` draws them identically to the game.
  In Vita3K, with a `libshacccg.suprx` from a Vita, every shader Jak 1 draws
  compiles, and a replayed Geyser Rock frame matches the desktop's (PSNR 26.3 dB
  with DXT5 textures, 28.7 dB without, below). Each kind of renderer alone
  matches too. Not run on a Vita.
- The game runtime draws with that renderer: `vita:runtime` builds it in, and
  the game boots on the screen in Vita3K, with compiled shaders cached across
  runs. `vita:boot` reaches play with the display at `training-start` (Geyser
  Rock) and `village1-hut` (Sandover, with beach loaded next to it), with no
  OpenGL errors. `vita:frame` draws the same frame as the desktop at a continue
  point and compares the two: the Vita's renderer against the desktop's on the
  same frame, PSNR 28.8 dB at Geyser Rock and 27.1 dB at Sandover (below).
  `vita:walk` does that at every level. Without the display (`--no-display`)
  both places are reached as before.
- Jak 1 plays in Vita3K from boot into Sandover, with the display, sound and the
  Vita's controls in one runtime (`mise run vita:play`): the title, New Game
  (saved to the memory card), the intro, Geyser Rock with Jak running, jumping
  and attacking under pad input, the warp gate to Sandover, a save there, and a
  second boot that loads it from the title's menu. Pad input comes through the
  command channel, not deterministic mode. The intro's scenes are skipped with
  triangle after 20 s, and Geyser Rock's four power cells, which open the warp
  gate, are given through the command channel. Jak rides the flut flut
  (`vita:mechanics`), and Klaww's, the dark eco plant's and Gol and Maia's
  fights start and run (the robot's blue stage to its dark eco bomb, its hits
  given); desktop pad scripts replay frame for frame at those three continue
  points too. With the display, every continue point three times over (222 level
  loads, 49 minutes) runs in one Vita3K session. Earlier sessions played the
  training course, Klaww's rounds and the robot's whole fight by pad; the user
  decided against scripted playthroughs (slow and flaky), and those scripts are
  gone (How the plan changed).
- The desktop and Android builds still compile with the Vita work merged
  (checked on `vita/port` after the M4 merges of vita/jak2 and vita/cleanup):
  the desktop `gk`, goalc, decompiler, extractor and render-replay build on
  macOS arm64, and goalc-test passes (1750 tests with CI's filter).
  `android:native` builds arm64 in full (NDK 30.0.16248370). On this Mac its
  x86_64 pass stops at the NDK's yasm, an x86-64 binary that needs Rosetta 2;
  with `ninja -k 0` every C and C++ file of that pass compiles and the extractor
  links, so only the kernel's x86 assembly and the final `gk` link are unchecked
  there (the dev tool `sndplay`, which `android:native` doesn't build, doesn't
  link for Android: no `stdc++fs`, as on the android branch). Linux and Windows
  are still unchecked.

- Jak 2 ([README](README.md#jak-2)): goal2c translates all of it (840 objects,
  17638 functions), and on the desktop every Jak 2 function runs translated in
  mixed mode with the native kernel: `desktop:goal2c-suite --game jak2` matches
  goalc's code frame for frame at the start of all 52 levels on the disc, at the
  title (its menu included), in the intro and in three places with `-debug` (57
  of 57; only `demo-start` is left out, see the README). The Vita runtime builds
  for Jak 2 (`Release-vita-jak2`, `OGVT00020`, 17.3 MB) and, in Vita3K without a
  display, boots to the title in 6 s and jumps to each place (`vita-jumps.py`).
  With the display it draws the title screen and, from the command channel,
  plays in Haven City:
  `vita:boot --game jak2 --place ctysluma-start --audio --walk` passes (sound at
  -42 dBFS, 18.8 m walked with the Vita's left stick, no OpenGL errors). Big
  levels' shrub trees go to the GPU in 4 MB pieces, so strip and atoll load
  whole; the sweep of every suite place with the display is in the measurements.
  `vita:suite --game jak2` starts play at the 53 suite places in one Vita3K run:
  53 of 53 without the display, with narrowing and typed calls (VPK 16.6 MB),
  and 53 of 53 with it, in one session (the level heap, the renderer's per-level
  draws in it, and 30 MB less baseline). `vita:play --game jak2` plays a new
  game from the title through the intro's four scenes into the prison, walks and
  jumps there with sound, saves, and loads the save after a restart.
  `vita:walk --game jak2` puts a frame of every level next to the desktop's
  (measurements, "Every Jak 2 level").

- Jak 3 ([README](README.md#jak-3)): goal2c translates all of it (1033 objects,
  22572 functions; 1034 objects to LLVM IR for the Vita), and every function
  runs translated in the desktop game in mixed mode. The desktop suite
  (`goal2c-mixed.py --game jak3 --suite`) passes 94 of 94 checks (405568
  frames): goal2c's code computes what goalc's does at every continue point. The
  Vita runtime builds for Jak 3 (`Release-vita-jak3`, `OGVT00030`, 20.1 MB) and,
  in Vita3K, plays from boot: `vita-play-jak3.py` starts a New Game, plays
  through the intro's scenes to the arena in Spargus (`wasstada`), walks and
  jumps there, saves, and loads the save on a second boot, with sound in every
  phase and no OpenGL errors or invalid accesses (`vita:play --game jak3`).
  Since the M4 merge it has Jak 2's level heap too: in that run newlib's heap
  had at most 116 MB in use (arena 142 of 156) and the level heap peaked at 28
  of 60. `vita:boot --game jak3 --place wasall-start --audio --walk` passes in
  the desert by Spargus, and `vita:suite --game jak3` starts play at its suite's
  90 places without the display: 90 of 90 in one Vita3K run. With the display:
  90 of 90 in one Vita3K session too, with no OpenGL errors,
  `vita:suite --tasks` starts the story's tasks with their progress
  (`play-task`), and `vita:walk --game jak3` draws 17 of 18 levels next to the
  desktop's.

## Next

First, the GPU crash on a real Vita (Jak 1, village1), see
[On a Vita Slim](#on-a-vita-slim):

1. Find it without crashing the console where possible: each crash needs the
   user to hard-reset the Vita, so test from code reading, Vita3K and the
   desktop first, and only bring a run to the Vita that tells several suspects
   apart at once. Suspects not yet ruled out:
   - vitaGL's physically contiguous pool as GPU memory for Jak 1 (24 MB, set in
     this session to make room for GOAL memory, `vita_display.cpp`): every
     hardware GPU crash ran with it, and it was never used on hardware before
     (Jak 3 only used it in Vita3K). Trying 2 MB again needs the main memory
     back from somewhere else.
   - Our vitaGL patches (`vita/patches/`), above all the one that keeps a
     framebuffer's depth across another framebuffer being drawn to (sce_gxm
     scene handling): never run on hardware before.
   - tfrag and tie (village1 is the first level that draws them), merc, generic,
     and the "other" renderers village1 uses and the title doesn't (eyes,
     shadow).
   - sce_gxm limits vitaGL doesn't enforce and Vita3K ignores (texture size and
     format, vertex stride and attribute formats, uniforms). Ruled out on
     hardware: shrub (crashes with it off), the ocean renderers (crashes with
     them off), and everything `OG_VITA_DRAW_CHECK` checks (zero violations up
     to the crash: indices within buffers, element ranges, no deleted or empty
     buffers or textures). A code reading of these suspects was in progress when
     the session stopped.
2. Jak 2's and Jak 3's memory budgets on hardware: like Jak 1's, they were sized
   in Vita3K, which doesn't count the app's own code and system modules (about
   28 MB for Jak 1; Jak 2's and 3's executables are bigger). Size them the way
   Jak 1's now are (`vita_platform.h`) before their first hardware run.
3. The M5 milestone, stopped when desktop captures kept opening fullscreen over
   the user's screen (fixed: `OG_FORCE_WINDOWED`, which `replay.py` sets; check
   every script that starts gk with a display uses it). Its state: the
   `vita/render` branch (worktree `vita-port-render2`) has uncommitted glow
   shader work; `vita/backend` (worktree `vita-port-backend`) is committed but
   not merged; the Jak 3 track left uncommitted work in this worktree
   (`game/CMakeLists.txt`, `game/vita/vita_platform.cpp`: a lock around newlib's
   FILE slots for "desertf.fr3 ends early"), which the hardware builds included.
   Neither branch is merged into `vita/port`.

Then the user's reports from the screenshots (all games):

1. Glows show through walls on the Vita (Jak 2's lamps, eco vents and guards'
   lights; Jak 1's too). The Vita skips the glow probes (`GlowRenderer.cpp`,
   `OG_VITA_GLOW_PROBES`), so every glow draws as if visible. Make the probes
   work instead: vitaGL can sample a depth buffer as a texture (its
   copy-from-read-framebuffer path), each probe can be a depth-tested draw
   against the scene's own depth buffer, or, the PS2's way, the probes draw into
   the render target's alpha and the downsample pass reads it. It must not bring
   back the lime and orange skies of a mid-frame framebuffer switch. Check Jak 1
   (village2, the mountain pass) and Jak 2 scenes with glows behind walls.
2. Square tiles of a different shade across the ocean (Jak 1, Geyser Rock).
   Likely cause, from reading only: `OceanTexture::make_texture_with_mipmaps`
   draws each mip level through `glFramebufferTexture2D(..., level i)`, and
   vitaGL's `glFramebufferTexture2D` drops the level, so every pass draws into
   level 0 and levels 1 and up are never written. Confirm (dump the levels or
   compare with the desktop at the same continue point), then fix under
   `__vita__`, and check Jak 2's ocean too.

Shaders compiled ahead of time:

1. Ship compiled shaders in the VPK, as retail games do. Now the first start
   compiles every shader on the Vita with libshacccg (several minutes on a Vita
   Slim, a vitaGL logo spinning; about 60 s in Vita3K), and every user must
   first extract `libshacccg.suprx` with ShaRKF00D. vitaGL's shader cache
   (`vglSetShaderCachePath`, `ux0:data/opengoal/shader-cache`) keeps what it
   compiled, so: generate the cache at build time (in Vita3K, which runs the
   same libshacccg; or taken from a Vita), pack it into the VPK or the bundle,
   and have vitaGL find it on a user's first start. A check must show every
   shader the game draws is a cache hit (the key is the shader text the runtime
   sends, so any change to a shader or its translation regenerates the cache).
   Then find out whether vitaGL can start without libshacccg when every shader
   is cached (it loads the module at init), which would drop the ShaRKF00D step;
   Sony's compiler itself can't be shipped. Do it for all three games.

Jak 3:

1. Jak 3's memory margin with the display. `vita:suite --game jak3 --display`
   passes all 90 places in one session now (measurements), with newlib's largest
   free block at least 14 MB, but the level heap peaked at 59 of 60 MB and 21 of
   the loader thread's allocations (51 MB, the biggest a 7.4 MB tie index list)
   went to newlib instead. Tie instancing (one copy of each prototype's
   vertices, the PS2's way; railb's tree has 6,598 prototype vertices for 1.48
   million instance vertices) would take most of the rail levels' 28 and 19 MB
   of tie vertices, and their index lists with them. vitaGL's ring for per-frame
   data (15 MB, 5 MB a frame) took up to 11 MB in a rail frame: the rest is
   allocated from its pools and freed 4 frames later; a bigger ring took that
   memory from the pools for good and was worse (tried, 30 MB). The Vita's pools
   may fill differently from Vita3K's; the memory lines now say what each can
   still give (README). Vita3K itself still dies at boot now and then right
   after another session was killed (MoltenVK GPU timeout).
2. The physically contiguous pool (24 MB) for Jak 1 and 2 too: free memory for
   them. Jak 2's display suite passes with the changes that apply to every game
   (the level heap scope, 20-byte tie vertices, the debug and particle buffers)
   and newlib's arena stayed at 100 MB or less; Jak 1's display checks weren't
   run.
3. `vita:suite --game jak3 --tasks`: 60 of 61. The desert beast battle's turret
   no longer breaks the next jump (the suite stops the player before
   `play-task`). factory-assault fails alone too: loading `lfaccar`, the
   `faccar` DGO overruns its level heap by 44,448 bytes ("dgo file header ...
   has overrun heap") and the kernel stops. The desktop does the same with
   goalc's code (`GOAL2C_PROGRESS=59 GOAL2C_JUMP=factoryc-start`, no display):
   not the Vita's. The debug menu's play of that task loads a level layout the
   PC's bigger objects don't fit; the suite could skip it or start it another
   way.
4. The screenshot sheet's differences (measurements, "Jak 3's levels drawn"):
   railb-start ran out of memory in the walk's deterministic run; the sun's glow
   through walls (wascitya) and the sky's streaks are the glow and sky items
   above.

Jak 2:

1. Jak 2's memory margin. `vita:suite --game jak2 --display` passes every place
   in one session. newlib's arena had reached 153 MB of its 156 there (145 of
   156 with the profiler's 9.5 MB back); on the runtime with 20-byte tie
   vertices and without the idle debug and particle buffers it stayed at 100 MB
   (88 used, 55 MB in one free block), and the level heap's peak was 50 of 60. A
   soak (the suite's places three times over, as Jak 1's) would show whether
   that holds; the renderers' CPU buffers sized for the desktop (DirectRenderer
   5 MB, Merc2 5 MB, Generic2 4.7 MB, merc vertices 4 MB) and the IOP's 11
   coroutine stacks (5.6 MB) are what's left of the 78 MB baseline. (Jak 2 has
   no hfrag renderer: `init_bucket_renderers_jak2` makes none.)
2. Glows through walls: the most visible difference in `vita:walk --game jak2`
   (measurements). The first of the user's reports above.
3. The sky's clouds at `mountain-start` streak out from the horizon on the Vita,
   where the desktop draws soft clouds (`vita:walk --game jak2`; the same before
   and after the skull gem fix). It's the renderer on vitaGL, not the runtime:
   the replay app draws the same streaks from the Vita's capture with
   `--only sky-draw` (29.61 dB against the desktop's drawing of it). The sky is
   drawn by the direct renderer with perspective texture coordinates (STQ,
   divided per pixel in `direct_basic_textured.frag`); how precisely they reach
   the fragment shader on the Vita, and the cloud texture the texture animator
   builds, are the next things to look at.
4. `demo-start` (left out of the desktop suite): the jump leaves ctywide's
   `traffic-manager` running after its level is gone, in freed memory. A jump
   that kills it, or a demo-start reached the game's own way. A jump from the
   title while its intro scene plays fails the same way and more: the scene's
   cleanup calls the dead title level's code and the game goes back to the title
   (`game-start` failed twice in `vita:suite --game jak2`). The suite now stops
   the scene first (`kill-by-type scene-player`) and waits out level loads, and
   so does the deterministic jump (`GOAL2C_JUMP`, desktop and Vita); `start`
   itself could do both.
5. `vita:replay-check` (`vita-replay.py --game jak2` is ready; the desktop's
   no-FMA build needs Jak 2's deterministic fixes); the play from the prison on
   (the fortress escape into Haven City) by the command channel; mechanics and
   progress (`GOAL2C_PROGRESS` is Jak 1's: Jak 2's tasks are `game-task-node`s).
6. Jak 2's data bundle is 5 GB (4.3 GB of it streams and music); a Vita's memory
   card holds it, but copying it takes time.

Jak 1:

1. Run `vita:play`'s path on a Vita by hand (README's
   [On a Vita](README.md#on-a-vita)): New Game, the intro, Geyser Rock, the warp
   gate (after the training course), Sandover, a save and its load. It's the
   first time the whole runtime would run on a Vita: frame rate, memory (13 MB
   of main memory is left), the audio thread's load, 30 fps (`(fps 30)` in
   `pc-settings.gc`, which paces by two vertical blanks).
2. Memory with the display: the intro peaks at 200 MB of the 280 MB heap (arena
   217 MB), down from 212 MB, and vitaGL still puts most levels' vertex buffers
   in the heap because its 96 MB video memory pool holds textures and render
   targets. Next: tie's vertices (32 bytes, every instance baked in) and the
   renderer's CPU-side copies, and DXT1 for textures without partial alpha.
3. Vita3K on this Mac lost its Vulkan device (MoltenVK: out of device memory,
   then GPU timeouts) in 2 of about 12 runs of the game with the display, once
   with two Vita3K instances at once and once at startup with two Android
   emulators running. Nothing in the game's log; the run stops. Another
   `vita:play` run (the cleanup track's review) ended when Vita3K shut down 4 s
   into the intro with "Shutting down game" and no exit from the app, while
   another track's Vita3K runs were going: likely a quit or SIGTERM from
   outside. `vita3k-run.sh` could report that case apart ("Vita3K quit without
   the app exiting") and who sent the signal, so the checks can count it as the
   host's.
4. Run `spike`, `spike_ext` and the bench on a Vita (steps at the end of
   [the bench's results](#goal2cs-c-against-its-llvm-ir-phase-0) and in the
   README's [On a Vita](README.md#on-a-vita)). Their numbers replace the Vita3K
   ones here. The backend is already chosen (LLVM IR); the bench now only says
   how fast it is.
5. Long sessions running out of newlib's heap (the runtime stopping by itself):
   a 70-minute driven session ended in an abort with the arena at all of its 279
   MB and about 136 MB in use, and a 20-minute one at the final boss ended the
   same way (arena 279 MB, about 160 MB in use). Session 5's heap-growth log
   named the cause: of 6248 growths in that session, 5838 came while merc drew
   (its `common-pri` and `l0-pris-merc` buckets), 512 KB each. vitaGL copied
   merc's 512 KB bone buffer to new storage for each `glBufferSubData` while the
   GPU might still read it, once per level per flush, several times a frame, and
   in newlib's heap those copies broke the free memory into pieces. Fixed
   (8b7ccab5f): on the Vita each frame's flushes write their bones into that
   frame's buffer of a ring of six through `glMapBufferRange`. `vita:frame` at
   `village1-hut` draws the same (27.67 dB) and its boot.log has no growth from
   merc. The sprite renderer's flushes were next (storage of each flush's own
   size, 270 to 430 KB): now the batch's full size each time (031ccd86e). Soaks
   at the final boss are in the measurements ("Long sessions"): the arena now
   levels off near 200 to 211 MB with about 160 MB in use, where it reached its
   279 MB limit before. Not shown on a run of an hour or more. Left: merc's
   blend-shape vertex buffers (`glBufferData` per effect per frame) churn
   smaller blocks. Earlier leads, kept: `vita3k-run.sh` stops only its own
   Vita3K (a `pkill` once stopped other runs of the same VPK), and the Vita
   never opens the DECI2 listener. Not fixed for every session: in session 6 a
   25-minute driven session at the final boss with the display (the robot
   fight's development: every stage, deaths and continues, several command
   channel requests a second) ran out of heap on the current build
   (measurements, "Long sessions"). The arena grew in steps while use stayed
   near 165 MB, the last growths after 1 KB allocations outside any renderer.
   Next: tie the steps to game events (continues, stages) and to the command
   channel's own traffic (each request opens files; newlib gives each `FILE` a 1
   KB buffer), which a normal session doesn't have. The command channel alone
   doesn't do it: two headless sessions at `finalboss-fight` side by side, one
   answering 15,000 requests over 11.7 minutes and one idle, both held the heap
   at 40 MB (arena 40 and 41 MB) with no growth past boot. Session 7 found the
   display's part: level loads. `vita:suite --display` (74 level loads in one
   run, about 16 minutes) took the arena to 273 of its 279 MB with up to 229 MB
   in use, its free memory in about a hundred pieces under 1 MB
   (`OG_VITA_HEAP_MAP`, a map of newlib's heap with the callers of what's in
   it). Levels came and went among small long-lived blocks, and vitaGL's level
   buffers that overflow video memory came and went in the heap too. Now the
   renderer's loader thread allocates from a level heap of its own (56 MB, peak
   48 or 49 over every level; it falls back to newlib's heap when full, which
   hasn't happened), and newlib's heap is 224 MB. The suite with the level heap:
   arena 165 MB, at most 139 MB in use. Giving vitaGL's main memory pool 32 MB
   of the heap as well didn't help: village3's 18 MB tie buffer went to the heap
   all the same, and a run of the suite's places three times over (222 level
   loads in one session) then ran the 192 MB heap out twice (a 1.7 and a 3 MB
   `new`, 13 and 27 minutes into a session, arena 190 of 192). Session 8 fixed
   the rest, and a soak of 222 level loads in one session with the display now
   passes (measurements, "Long sessions"):
   - Tie and tfrag trees go to the GPU in pieces of at most 4 MB, as shrubs do
     (Klaww's tie tree is 24 MB; it and 12 to 36 MB buffers found no piece that
     big). Each draw becomes one draw per piece, so culling is unchanged and
     `vita:walk`'s renderers alone are within 0.05 dB (village3: 0.4 dB).
   - With the pieces alone the soak stopped earlier (13 minutes): newlib's heap
     had 70 MB free in pieces under 1 MB, 38 MB of it vitaGL's GPU buffers (what
     overflows video memory) among small long-lived blocks. vitaGL's main memory
     pool now takes them: 40 MB of newlib's heap moved to it (184 MB), which the
     pieces made possible (an 18 MB tree found no room there before).
   - The native kernel's leak of saved stacks (every GOAL thread killed while
     suspended, 10,629 after two passes) is collected by walking the process
     tree from `*active-pool*`: a copy is kept when some thread there names it
     exactly as `thread-resume` looks it up, wherever GOAL moved its process.
     The soak collected 29,114 and ended with 119 in use; no thread resumed
     without its stack, and `vita:play` (the training door's cell, which the
     earlier collector broke) and `vita:mechanics` pass.

   The cleanup track found the 61 MB with no known caller: the heap map's owner
   table kept the latest allocation per slot, so short-lived blocks pushed out
   long-lived ones' callers (now a table of live blocks), and 32 MB was
   allocated before `main`, in static constructors: every game's text font bank
   built its tries (22 MB) and the global profiler its event buffer (9.7 MB). On
   the Vita both now wait for their first use, and newlib's heap at `main` went
   from 32 MB to 373 KB. The soak of 222 level loads now peaks at 149 of its 184
   MB (was 175), with 106 MB in use (measurements, "Long sessions"). Left: a
   soak of play rather than level loads, and Jak 2's baseline (Jak 2 item 1),
   which the same fixes should lower (untried).

6. Bosses: `vita:mechanics` starts each fight and runs it (Klaww's first
   barrage, the plant going for Jak, the robot's blue stage to its bomb with its
   hits given). Whole fights on the Vita runtime need a person: by hand on a
   Vita, or recordings of a person's play replayed
   (`vita:replay-check --replay`).
7. A Vita3K kernel test app (processes that suspend, `go`, throw, die and move)
   comparing its trace with the desktop's, now that replays compare whole
   frames.
8. Phase 2 on a Vita: run `opengoal-jak1-n0t0.vpk` and
   `opengoal-jak1-default.vpk` (both in `~/.cache/jak-vita-port/m3int/`, built
   from the merged tree with every pointer-like argument typed; today's default,
   typed where exact, is
   `~/.cache/jak-vita-port/cleanup/opengoal-jak1-default.vpk`; steps in the
   README's [On a Vita](README.md#on-a-vita)) through the same deterministic
   play and compare their `[perf]` lines, and run the updated bench. Then, if
   narrowing pays: narrow more by proof (loop counters: `dotimes` keeps an `int`
   64-bit, which needs a range analysis), and find which structure-typed
   registers hold something other than an address (level 2 breaks replays from
   frame 1). Calls to the C kernel's functions with a typed signature go through
   an adapter (an extra call): typed entries for them would remove it.
   Pointer-like arguments in 32 bits (`p`) are back on, exactly. The
   `finalboss-fight` replay's DMA difference (frame 952 on, 268 of 4203 frames,
   a particle off by about 2 cm; game state equal) was a real bug, not float
   rounding: `collectables.gc` spawns a part-tracker with
   `(process->handle self)` as `part-tracker-init`'s
   `(pointer process-drawable)` argument, which it keeps in a `uint64` for a
   callback's `handle->process`. In 32 bits the pid was gone, the callback found
   no process, and the particles stopped following the health pickup (found with
   `GOAL2C_MEM_DUMP` at frames 951 and 952, diffing the part-tracker). A runtime
   check (`GOAL2C_CHECK_WIDE=1`) then found `add-rider!`
   (`collide-shape-rider.gc`) losing the pid of whatever rides a moving platform
   the same way. Now goal2c keeps a `p` parameter 64-bit where the body, given
   all 64 bits, reads the upper half, and a call's `p` argument 64-bit (through
   the adapter to the 64-bit entry) unless its value is proven zero-extended.
   With the check on, the three replays and `vita:suite` log no lost upper half.
   What's left 64-bit could narrow further with better proofs: pointer
   arithmetic (`&+`, `&->`) and `pp` aren't proven zero-extended, and a call
   that isn't proven could branch to the 64-bit entry instead of going through
   the adapter. Pointer-like returns (`P`) are still truncated as their type
   says, as before; no check covers them yet. A gap the review found, not seen
   in practice: the callee rule analyzes a body whose own typed calls keep their
   current 32-bit `p` arguments, so a function that only forwards its `p`
   parameter to another typed call counts as not reading the upper half and
   stays `p`; a handle passed to it loses its pid before the next callee, which
   became `w`, reads it, and `GOAL2C_CHECK_WIDE` can't see it (the value is
   already zero-extended there). Fix: expand typed calls' `p` arguments as `w`
   in that analysis, or check `p` parameters in the 64-bit wrappers (a trial of
   the latter found no case on the suite's and the finalboss replay's paths).
9. The renderer in the game runtime: the distort sprites (heat haze) are off on
   the Vita (`OG_VITA_DISTORT=1`): their copy of the frame, a mid-frame
   `glBlitFramebuffer` from the render FBO, lost what the frame had drawn in
   Vita3K (the lime and orange skies). They need a copy that keeps the frame,
   and a look on a Vita. Glows are drawn unoccluded (no depth textures for the
   probes). Also left: the PS2's constant-alpha blends in the shaders
   (`vitagl_compat.cpp` picks the nearest factors sce_gxm has), 32-bit integer
   attributes (`FullScreenDraw`), DXT pre-encoding in `vita:data` (load time),
   and the render thread. With the display the deterministic game's frame N
   isn't quite the same frame on both sides where the camera moves, so
   `vita:frame` compares renderers on the Vita's own frame.
10. Audio and input on a Vita: the audio thread's load on its core (989snd's
    mixer is per sample, in C++), underruns, and the controls by hand (README's
    [Audio, input and saves](README.md#audio-input-and-saves)).
11. Renderer: run `replay.vpk` on a Vita (README's
    [On a Vita](README.md#on-a-vita)) for the hardware comparison and frame
    time.
12. Explained in session 6: `snow-start`'s black frame in `vita:walk` is the
    game's own blackout. The Vita's capture of frame 1600 has display alpha
    (`pmode_alp`) 0: with the display, the Vita's game is in a continue's fade
    there (its log enters snow three times and links the sage's intro scene
    again), which the runtime shows as black and `render-replay` doesn't draw.
    At frame 2400 the Vita's frame matches its capture drawn on the desktop at
    38.1 dB. The earlier bisects with `OG_RENDER_ONLY` were all black on the
    Vita for that reason. `vita:frame` now reports `pmode_alp` and `blackout`,
    and `vita:walk` draws a blacked-out place again 800 frames on.

## How the plan changed

- **Narrowing by proof, types only at calls.** The plan narrows pointers,
  basics, symbols and `int32` by type. goalc's `+` on two `int32`s is a 64-bit
  add typed `int32`, and some structure-typed registers in Jak 1 hold something
  other than an address: narrowing those by type (level 2) makes
  `vita:replay-check` differ from the first frame. So registers are narrowed
  only where the IR proves it exact, and types are used at calls, where both
  sides agree on a signature.
- **Typed calls check the callee's signature.** A caller's view of a function
  type and the callee's own can differ (`object` against a process type), and
  the runtime calls GOAL functions with the 64-bit convention. So each function
  keeps its 64-bit entry, the typed entry sits beside it in the function object
  with its signature's code, and a caller calls it only when the codes match. A
  `none` return can't be 32 bits: some callers use what such functions leave in
  the return register (the DMA broke before the first level).

- **The intro, not a level, sets the memory budget.** A new game's intro has
  village1 next to misty, then beach, then training, so three loads happen next
  to a big level. The plan sized memory for two levels. Streaming the fr3
  decompression (the plan's pre-encoding wouldn't have helped here) and cutting
  buffers the Vita doesn't use made it fit in the same 365 MB.
- **No scripted playthroughs.** Sessions 3 to 8 scripted Geyser Rock's training
  course, Klaww's rounds, the dark eco plant and the robot's whole fight by pad
  (a route planner over the collision mesh, closed-loop steering, jumps timed by
  height). They took minutes each and failed now and then on a loaded machine
  (the precursor door, Klaww's bridge, the robot's light eco), and the user
  decided against them. Checks now get past such parts with continue-point jumps
  and the command channel (cells given, a boss's stage hits given, Jak put in
  place), with short pad inputs where the input itself is checked (run, jump,
  attack, the flut flut, the warp gate), and recordings of a person's play when
  there are some. `vita:play` went from 15 to about 4 minutes.
- **"Playable" is checked by a script, with the training course skipped.**
  `vita:play` drives a new game through the command channel's pad input and
  steers Jak from his position. Collecting Geyser Rock's four cells by pad input
  would need a recorded route that survives timing differences (jak-vita's
  recording drifts here), so the cells are given; the gate, the warp and
  everything after are played.

- **Vita3K's limits shape the Vita's draws, behind a switch.** Without memory
  mapping (MoltenVK), Vita3K copies each draw's vertices into a ring per scene
  and skips draws once it's full, which hid actors and shrubs. The fix that
  suits Vita3K, batches spanning 1024 vertices, costs a Vita six times the
  draws, so it's in Vita3K's `emulator-env.txt` only and a Vita keeps 16-bit
  batches. Likewise the distort sprites are off until they're seen on a Vita.
- **Textures compressed on load first, pre-encoding later.** The plan has
  `vita:data` pre-encode DXT1/DXT5. Measured, textures are a small part of a
  level (12-14 MB with mipmaps, against 46-54 MB of unpacked tie), so the first
  step was cheaper: vitaGL compresses each mip level to DXT5 as the loader
  uploads it, and the loader keeps only tie's drawn level of detail (a third of
  it). Pre-encoding still saves load time on a Vita, and DXT1 for textures
  without partial alpha would halve them again.
- **64 MB of GOAL memory on the Vita.** The Vita commits all of a memory block,
  and retail Jak 1 uses under 63 MB of the desktop's 128 (no debug heap), so the
  Vita's GOAL memory is 64 MB, which left the room for the renderer.
- **Input reads SceCtrl, not SDL3's Vita gamepad.** SceCtrl is what SDL's Vita
  backend reads anyway, in the PS2 pad's bit order. With the display, the
  SceCtrl reader replaces what the input manager read for pad 0, so one mapping
  (shoulders as L1 and R1, the rear touchpad for L2, R2, L3, R3) is in use and
  the command channel's `ctrl` checks it. SDL's rebinding isn't used.
- **Audio is compared paced.** Without a display the game runs unpaced, so the
  title's intro advanced at a rate that depended on the machine and no two
  platforms' audio lined up. `--headless-fps 60` paces both sides as a display
  would.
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
- **The native kernel is checked on the desktop first.** jak-vita planned its
  ARM kernel but ran x86 for it on the desktop. Here the same C++ design runs on
  arm64 primitives in mixed mode, so the suite compares it with goalc's kernel
  in every check before the Vita runs it. Two things only showed that way: a
  catch frame's context doesn't fit the frame on arm64 (it's kept on the host,
  keyed by an id in the frame), and a jump path that didn't set `sp` must pass
  0, so the IR zeroes its `sp` and `lr` locals as the C does.
- **Batches at once.** jak-vita moved Jak 1 over in nine batches. Here, once the
  runtime fixes were in (the stack scrub, the callee-saved registers across a
  throw), engine and levels went in together and the suite bisected the rest.
- **Memory is tighter than the plan assumed.** GOAL memory plus two large
  levels' renderer data doesn't fit the normal 240 MB, so phase 3 plans on
  extended mode.
- **Denormals flush in all float math in Vita3K**, VFP included, not only in
  NEON. Replays compared with the desktop must expect it; the bench's `--fz`
  reproduces it there.
- **The renderer is checked from frame captures.** A capture holds only what the
  renderers read (the DMA chain, texture pages, merc's bones: 350 KB), so the
  Vita draws a desktop frame without the game, and the desktop's `render-replay`
  gives the reference. Captures in deterministic mode repeat exactly.
- **Shaders go through vitaGL's own GLSL to Cg translator**, fed GLSL ES 1.00
  declarations that `vita_glsl.cpp` rewrites from the shared sources. Checked on
  the desktop with vitaGL's translator and NVIDIA's cgc, and in Vita3K with
  libshacccg. Integer attributes are read normalized: MoltenVK can't use
  sce_gxm's unnormalized integer formats as Vita3K translates them.
- **Restarts and large indices are handled at draw time**, in
  `vitagl_compat.cpp`, not in the level data: every renderer that uses primitive
  restart works unchanged. Static index ranges are lowered once and kept; the
  background's per-frame index lists are lowered each frame, a CPU cost to
  measure on a Vita (emitting triangle lists directly in
  `make_index_list_from_vis_string` would remove it).
- **vitaGL is patched** (`vita/patches/`) to keep framebuffer depth across
  render target switches. Forcing depth load and store costs memory bandwidth on
  a Vita; rendering the ocean, sky and eye textures before the main scene would
  avoid it.
- **vitaGL is built from source** (same commit as the package) for uniform
  blocks, `textureSize` and libshacccg's messages. Its shader cache stays off:
  cached shaders lose their uniform blocks.
- **32-bit sizes in files.** `Serializer` and the zstd header wrote `size_t`, so
  the 32-bit Vita misread the desktop's fr3 files. They're 64-bit everywhere
  now, with unchanged bytes on 64-bit hosts.
- **Executable memory works in Vita3K** (16 MB), so decision 4's later step,
  code compiled on the host and sent to the Vita, stays possible.
- **The Vita runtime came before phase 1 and 2 finished.** goal2c already
  translates all of Jak 1 (only the kernel's 8 asm functions are left, and the
  runtime has them natively), so the runtime boots the whole game natively now,
  with 64-bit values, before mixed mode has validated every file on the desktop.
  Mixed mode stays the way to check a file's C.
- **A function object holds a native pointer, not a table index** (decision 1):
  on 32-bit ARM a pointer fits in the function object's first word, and calls
  skip a lookup.
- **The command channel is a file** on the memory card, not a socket: it works
  in Vita3K and on a Vita without a network, and over FTP with vitacompanion.
- **One translation of the kernel's jumps for the desktop and the Vita.** The
  runtime and mixed mode each taught goal2c the `.jr` jumps of `deactivate`,
  `enter-state` and `compute-alignment!`. The runtime's version left those
  functions out of mixed mode; mixed mode's installs them with the native kernel
  (`G2C_FN_KERNEL_JUMP`). The merge keeps mixed mode's, so the suite checks the
  same C the Vita runs. Top levels and untranslated entries stay Vita-only
  (`#ifndef G2C_PC_MIXED`). `(break)` calls `g2c_break`: a trap on the desktop,
  as goalc's code does, and on the Vita `g2c_rt_break`, which logs it and goes
  on, since there's no debugger to stop in.
- **The Vita runtime builds from the LLVM IR.** The native IR got what the C has
  outside mixed mode (top levels, untranslated entries, `g2c_rt_break`, the
  native pointer check), so `vita:runtime` builds clang's objects by default:
  518 files in about 40 s, against 3.5 min for gcc's C. The C stays buildable
  (`--c`) but isn't run in Vita3K any more.
- **`misty-start`'s heap overrun was a start in the middle of a load.** The
  title screen starts loading village1 after it begins; the command channel's
  `start` came during that load, killed the title level, and misty then overran
  the title's old heap by 101776 bytes. The desktop never saw it because its
  deterministic loads finish in the frame they're checked. No heap size was
  wrong: `start` now waits for no level to be loading.
- **`name=` reads past GOAL memory weren't seen with the IR.** The runtime
  track's C build logged 20 to 200 invalid reads in `name=` per level load;
  `vita:suite` scans Vita3K's log at every continue point, and the IR build has
  none. Not explained: likely the C's reads of uninitialized arguments, which
  differ between builds.
- **Vita and desktop frames compare bit for bit.** A replay at the same frames
  needs the same heap layout and the same float results. Heap: the PC port's
  path strings (fixed size in deterministic mode), `pc-get-os` (#f on the Vita,
  `'darwin` on the Mac: now `'vita`), and goal2c's link interning symbols that
  only unloaded debug-segment functions use (`g2c_rt_symbol_debug`). Floats:
  denormals (flushed on both, `GOAL2C_FLUSH_DENORMALS`) and clang's fused
  multiply-adds in the desktop's mips2c C++ (`OG_NO_FP_CONTRACT`, off by
  default). goalc's arm64 code and the IR have neither difference.
- **The renderer and the runtime were built apart, then joined.** The renderer
  was checked from desktop frame captures in a replay app of its own, the
  runtime without a display, on separate branches (`vita/renderer`,
  `vita/platform`). Merged into `vita/port`, one runtime draws, plays sound and
  reads the controls; `-DOG_VITA_RENDERER=OFF` still builds the one without a
  display, and the suite and replays run with `--no-display`.
- **Long sessions are a level-load problem, not a boss-fight one.** The soaks at
  the final boss pointed at merc and the sprites; a run of every continue point
  with the display showed the heap's growth comes from levels coming and going.
  The levels' data now has a heap of its own (the loader thread's allocations),
  chosen over smaller fixes because it keeps every level's many blocks out of
  the heap the renderer and the game share. Giving vitaGL's pool more of the
  heap was tried and undone. What's left is each level's biggest GPU buffer
  needing one piece.
- **Jak 3 takes Jak 2's memory layout whole.** Jak 3 was brought up with Jak 2's
  newlib heap and vitaGL pool but without the level heap Jak 2 got on its own
  branch at the same time. At the M4 merge Jak 3 took the level heap too, rather
  than keep a third layout: its play run from New Game then used 116 MB of
  newlib's 156 and 28 MB of the 60 MB level heap, where newlib alone had held
  152 MB of 185 before. Its display suite over many levels is still to run.
- **Jak 3's unpaced stall was the IOP's missing vblank, not frame rate.** The
  plan read the stall as music streaming in real time against 300 frames a
  second. The ISO queue showed the music stream's first page never taken:
  nothing signaled the IOP's vblank without a display, and Jak 3 feeds its VAG
  streams there. A slow Vita can't hit it (every displayed frame signals one).
- **Jak 3's rail levels fit without tie instancing.** The plan's fix for the
  rail levels was drawing tie instances from one copy of each prototype. Cheaper
  changes were enough for one session: tie vertices in 20 bytes instead of 32
  (16-bit s and t are exact, the tint is an index, the normal octahedral), the
  desert's hfrag loaded and uploaded in pieces, and two kinds of GPU memory
  nothing used: TFragment's debug buffers (13 MB) and the particles' storage
  sized to the batch, which vitaGL keeps 4 frames of (16 MB). Probing vitaGL's
  pools (allocate and free) found the last two; its own statistics are garbage
  in Vita3K. Instancing is still the way to a real margin.
- **Physically contiguous memory is a pool of its own.** The Vita leaves an app
  26 MB of it apart from main memory, and vitaGL had used 2. Jak 3 gives vitaGL
  24 MB of it; Jak 1 and 2 could take it too.
- **Klaww's rounds end with a retreat.** The big boulder kills Jak anywhere on
  the ledge, so the check runs back down the bridge ahead of it to a side isle,
  and reads how many planks are left to pick its way across.

## Done

Toolchain:

- [x] VitaSDK 2026.08 series (gcc 15.2), native arm64 on macOS, and pinned
      packages: vitaGL, vitaShaRK, libmathneon, SceShaccCgExt, taihen, kubridge,
      SDL3 3.4.20, zlib.
- [x] Vita3K build 4477, isolated from any other Vita3K install.
- [x] Unattended runs: install, run, timeout, app and emulator logs, and
      screenshots through a Vulkan layer.
- [x] `vita/hello`: vitaGL at 960x544, 60 fps in Vita3K.
- [x] `vita-elf-create` never runs out of room after the code: it appends its
      SCE data (4.6 KB for the runtime) to the code segment and failed ("segment
      1 overlaps") whenever the code ended within that of the data segment's 64
      KB boundary. The runtime and the test apps link with the toolchain's
      default script plus 16 KB before the data segment
      (`vita/linker-gap.cmake`). Checked with a small test ELF padded so its
      code ends 4 bytes to 17 KB short of a boundary (10 sizes): the default
      script failed at the 3 that left less than its 1.1 KB of SCE data, the gap
      at none.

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
- [x] `goalc-test` runs beside other runtimes on the machine. Its runtimes and
      compilers met on the fixed DECI2 port 8112, which `Deci2Server` binds with
      `SO_REUSEPORT`, so another process's runtime there (another checkout's
      goalc-test, a game) took the tests' connections: `Goal2*` failed with
      "replaced 0" now and then. Each run now takes three free ports of its own
      (`OPENGOAL_DECI2_PORT`, read by gk, goalc's listener and the tests; unset,
      the ports are the usual 8112 to 8114). With a listener held on 8112 by
      another process, the kernel and variable tests on 8112 hung (the holder
      took 17 connections) and passed on their own ports (it took none).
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
- [x] All of Jak 1 translated but the kernel's 8 asm functions (native, below):
      512 objects (kernel, engine, levels and the PC port's `goal_src/jak1/pc`),
      10025 functions, 4600 to 5200 of them loaded at each place (the levels
      loaded there, no debug segment). Every check of the suite passes (below).
      Every translated function is installed: 15 lambdas of 16 bytes, too short
      for the 20-byte jump patch, used to stay in goalc's code without a word;
      they get a 16-byte patch with a literal address now, and a check fails if
      any function is too short to patch. Getting there took, beyond jak-vita's
      batches: jak-vita's `bones.gc` change (zeroed blerc weights), masks in the
      DMA hash for padding that pc-port merc packets and shadow constants leave
      uninitialized, zeroed DMA buffers and a scrubbed process stack in
      deterministic runs, `x19`-`x28` saved across C to GOAL calls (a throw past
      C frames), and `(break)` translated.
- [x] The 11 kernel functions jak-vita leaves in goalc's code, natively: the 8
      asm-funcs (`return-from-thread`, `return-from-thread-dead`,
      `reset-and-call`, `thread-suspend`, `thread-resume`, `new` of
      `catch-frame`, `throw-dispatch`, `set-to-run-bootstrap`) in C++ on three
      arm64 primitives (context save, context jump, call on another stack),
      jak-vita's design for ARM and the one the Vita runtime uses on ARMv7
      (`GOAL2C_NATIVE_KERNEL`, README); and the three that move the stack
      pointer (`deactivate` of `process`, `enter-state`, `compute-alignment!`)
      translated by goal2c, in C and LLVM IR, with their jumps as `g2c_rt_jr`.
      Every check of the suite runs them against goalc's kernel.
- [x] A game-state fingerprint next to the DMA one, compared in every check
      (README, "goal2c and mixed mode").
- [x] `mise run desktop:goal2c-suite`: translate all of Jak 1, then a jump to a
      continue point of each of the 21 levels, 6 places with the progress their
      mechanics need and 3 booted with `-debug` (the debug segments' translated
      functions run too), 60 s of game time each, and jak-vita's recorded play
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

Vita runtime (phase 3):

- [x] `Release-vita` preset: gk with VitaSDK into `opengoal.vpk` (`OGVT00010`),
      extended memory mode, with the renderer on vitaGL and without the tools
      (`mise run vita:runtime`).
- [x] All of Jak 1 to C for the Vita (`vita:goal2c`): 518 of 518 objects
      byte-identical to the game's, 10076 functions and every top level; only
      the kernel's 8 asm functions left, which the runtime has natively.
- [x] Native code linked into objects: each function object's first word is its
      native function (decision 1, a pointer rather than an index).
- [x] The kernel on ARMv7: context save and jump, runs on another stack, thread
      resume and suspend with stack copies, catch and throw.
- [x] Adapters for the C++ functions GOAL calls (ARMv7 passes 32- and 64-bit
      arguments differently), mips2c thunks.
- [x] 32-bit fixes: libco's ARM switch saves d8-d15, Timer's nanoseconds with a
      32-bit `time_t`; newlib and VitaSDK fixes: threads started by static
      initializers, whole libpthread, no PIC.
- [x] Logs in `ux0:data/opengoal/log/`, a command channel from
      `ux0:data/opengoal/cmd/in.txt` (call, method, get, set, ps, level, start).
- [x] Data bundle (`vita:data`): `out/jak1/iso` onto the memory card of a Vita3K
      state folder of the runtime's own, or into a folder for a Vita.
- [x] Native code from goal2c's LLVM IR (the backend chosen for the Vita), the
      default for `vita:runtime`; `--c` for the C.
- [x] `misty-start` from the title: the heap overrun came from a start during
      the title's village1 load; `start` now waits for loads.
- [x] Every continue point on the disc (74) in one Vita3K run (`vita:suite`).
- [x] Desktop pad scripts replayed in Vita3K, every frame's game state and DMA
      chain compared with the desktop's (`vita:replay-check`).
- [x] The renderer in the runtime, on vitaGL: Geyser Rock and Sandover draw in
      play in Vita3K. Sandover had stopped Vita3K while beach loaded: the loader
      held a level's compressed file, its decompressed data and a copy of that
      at once (about 90 MB for beach), the copy's allocation failed and it was
      copied to address 0. Now the file is read in place.
- [x] Sound output: 989snd mixes on its own core and plays through
      `sceAudioOut`. The title's music and sound effects match the desktop's
      (below). `--audio-dump` taps the mixer on any platform.
- [x] Input: SceCtrl as the PS2 pad (shoulders as L1 and R1), the rear
      touchpad's quarters for L2, R2, L3 and R3, and pad input from the command
      channel. Injected input moves Jak and makes him jump at `training-start`;
      a SceCtrl sample injected before the mapping (`ctrl`) checks the mapping.
- [x] Saves: the PS2 game's folder on a PS2 folder memory card in
      `ux0:data/opengoal/memcards`, as on Android; settings in
      `ux0:data/opengoal/config`. A save at `village1-hut` survives a restart
      and loads from the title, and so do the settings (until this was fixed
      they went under `ux0:data/opengoal/ux0:data/...` and were never found).
- [x] Streamed audio: the title's Naughty Dog and logo intros, VAG streams the
      overlord reads from `VAGWAD.ENG`, play and match the desktop's.
- [x] One runtime with the display, sound, input and saves (vita/renderer and
      vita/platform merged), pad 0 from SceCtrl with the display too.
- [x] Jak 1 from boot into Sandover in Vita3K (`vita:play`): New Game, the
      intro, Geyser Rock, the warp gate, Sandover, a save and its load after a
      restart. The intro's levels ran the heap out until the loader decompressed
      levels as it read them, the DECI2 buffer shrank from 32 MB to 256 KB and
      collision meshes were dropped (below).
- [x] `vita:frame` and `vita:replay-check` run again: since GOAL memory became
      64 MB, goal2c's level jump wrote its data at 78 MB, past its end, and
      Vita3K faulted 600 frames in. The jump's data is just past the global heap
      on the Vita now.
- [x] The deterministic game no longer stops where the music changes (desktop
      with a window, and the Vita): the music load waited for a fade that only
      advances once per frame shown, while the EE waited for that load.
- [x] Rendering: the pink and black lines along background polygons were DXT
      mipmaps smaller than 4x4, which vitaGL never wrote (the chain now stops at
      4x4); the treasure chests' purple metal was etie's 10-bit normals, left
      out (now read as two 16-bit halves and unpacked in the shader).
- [x] 30 fps: `(fps 30)` in `pc-settings.gc` paces by two vertical blanks and
      the game runs 30 frames a second in Vita3K.
- [x] Memory: per-frame buffers get video memory only when they draw, sprite
      batches are Jak 1's size, and dropped levels of detail are never held
      (heap peak 212 to 200 MB in `vita:play`).
- [x] `vita:play --start training-start` reaches Sandover (the intro's task is
      closed as the intro's last scene does).
- [x] The flut flut, ridden by pad input (`vita:mechanics`).
- [x] Geyser Rock's training course by pad, all four cells (sessions 3 to 8; the
      script is gone, see How the plan changed).
- [x] Shrubs drawn once: since `vita/port`'s shrub pieces, each shrub draw on
      the Vita also ran the desktop's `glMultiDrawElements` with the unsorted
      list's offsets (twice the vertex copies in Vita3K, stray triangles).
      Shrubs are culled by instance group on the Vita (the desktop draws every
      shrub of the level each frame). `ogre-start` 0 skipped draws (was 623),
      `snow-start` draws again.
- [x] The dark eco plant's fight up to its lowered head, Gol and Maia's robot
      beaten and Klaww's rounds won, by pad (sessions 6 to 8; those scripts are
      gone, `vita:mechanics` now starts each fight and runs it).
- [x] `snow-start`'s black frame explained: the game's own blackout (a
      continue's fade, display alpha 0 in the capture); `vita:walk` draws such a
      place later.
- [x] Merc's bones without a 512 KB copy per flush in newlib's heap, the cause
      of long sessions running out of heap (Next item 5).
- [ ] On a Vita.

Phase 2, narrowing (goalc/c_backend/LLVMNarrow.h):

- [x] 32-bit registers where exact (`GOAL2C_NARROW=1`), off/on per build;
      `desktop:goal2c-suite --narrow 1` passes 35/35; `Goal2LLNarrow` tests.
- [x] The typed calling convention (`GOAL2C_TYPED_CALLS=1`): typed entries,
      signature codes in function objects, adapters; `OG_VITA_NO_TYPED=1` at
      runtime. Vita3K: `vita:replay-check` matches at three places, `vita:suite`
      74/74.
- [x] Code size and instruction counts measured (below); `narrow-measure.py`.
- [x] Per-frame CPU time in the runtime (`[perf]`, `vita-perf.py`).
- [x] The bench compares the 64-bit IR with narrowed and typed IR; it passes on
      the desktop and in Vita3K.
- [ ] On a Vita: the bench, and the two runtime builds through the same play.
- [ ] Level 2 (structure types assumed to hold addresses): breaks replays.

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
      recorded play of the vehicle and boss mechanics, which needs a player.
- [ ] Phase 2: 32-bit values by type, validated the same way. Done where exact,
      with typed calls (pointer-like arguments 64-bit where a handle can pass
      through them), in Vita3K and on the desktop, for both games; numbers on a
      Vita are still to take.
- [x] Phase 3 milestone: Jak 1 boots without a display and reaches a level, in
      Vita3K (`vita:boot`). Replays and hardware still to do.
- [ ] Phase 4: the Vita data bundle from an ISO, built on desktop.
- [ ] Phase 5: renderer on vitaGL, Geyser Rock first.
  - [x] Frame captures on the desktop, replayed identically by `render-replay`.
  - [x] The renderer and a replay app build for the Vita with vitaGL.
  - [x] Every shader Jak 1 draws compiles with libshacccg (Vita3K).
  - [x] A replayed Geyser Rock frame in Vita3K matches the desktop's.
  - [ ] The same on a Vita.
  - [x] In the game runtime: Geyser Rock and Sandover draw in play, close to the
        desktop's frame (`vita:frame`), in Vita3K.
  - [x] Every level and renderer Jak 1 uses, checked the same way: every level
        draws in `vita:walk` with the renderers alone at 26 to 44 dB, except the
        distort sprites (off on the Vita) and glow occlusion. The regressions
        after `vita/port`'s shrub pieces are fixed, and `snow-start`'s black
        frame was the game's blackout, not the renderer.
- [ ] Phase 6: audio and input. Done in Vita3K; the controls and the audio
      thread's load still need a Vita.
- [x] Jak 1 playable in Vita3K from boot through Geyser Rock into Sandover, with
      the display, sound, input and saves (`vita:play`; the training course was
      played by pad in sessions 3 to 8, its cells are given now). On a Vita:
      still to run.
- [x] Jak 1 over many levels in one run with the display: every continue point
      three times over (222 level loads, 49 minutes) in one Vita3K session.
- [ ] Phase 7: 30 fps on hardware.
- [ ] Phase 8: Jak 2 and Jak 3.
  - [x] Jak 2 translated by goal2c and checked in desktop mixed mode at the
        start of every level, the title and the intro (57 of 57).
  - [x] Jak 2's Vita runtime boots in Vita3K without a display and reaches each
        level by a jump.
  - [x] Jak 2 with the display, sound and input in Vita3K, into Haven City
        (`vita:boot --game jak2 --place ctysluma-start --audio --walk`).
  - [x] Jak 2 in every level with the display (52 continue points reach their
        level in Vita3K with sound; 4 places' walk check and 1 quiet place
        unexplained).
  - [x] A Jak 2 `vita:suite` (`--game jak2`): 53 of 53 places in one Vita3K run
        without the display.
  - [x] Jak 2 with the display over many levels in one run (53 of 53 suite
        places in one Vita3K session).
  - [x] Jak 2 from New Game, with saves (`vita:play --game jak2`: the intro to
        the prison, a save and its load after a restart).
  - [x] A frame of every Jak 2 level next to the desktop's
        (`vita:walk --game jak2`).
  - [x] Jak 2's renderers drawn from the Vita's own captures by the replay app
        and the desktop (`vita:replay --capture`: sprite and glow, merc and
        eyes, the texture animator). Shadow2 and Warp draw in none of the walk's
        frames.
  - [x] The walk's rendering defects fixed or explained: glows through walls (no
        depth texture on the Vita: explained) and the oracle's black disc
        (Vita3K's shader translation for the first texture format: fixed).
  - [x] Jak 3 translated by goal2c and checked in desktop mixed mode: the suite
        passes 94 of 94.
  - [x] Jak 3's Vita runtime boots in Vita3K and plays with the display, sound
        and input (`vita:boot --game jak3 --place wasall-start --audio --walk`).
  - [x] A Jak 3 `vita:suite` (`--game jak3`) without the display: 90 of 90 in
        one Vita3K run.
  - [x] Jak 3 from New Game into its first playable area (the arena), with a
        save and a load (`vita-play-jak3.py`).
  - [ ] The sky's streaks at `mountain-start` (Next).
  - [ ] Glows hidden behind walls on the Vita, and the ocean's mip levels (the
        user's reports, Next).
  - [x] Jak 3 with the display over many levels in one run
        (`vita:suite --game jak3 --display`: 90 of 90 in one session).
  - [x] Jak 3 unpaced without the display: the IOP's vblank (the music stream's
        stall explained and fixed).
  - [x] Progress jumps for Jak 3's tasks (`GOAL2C_PROGRESS`,
        `vita:suite --tasks`).

## Measurements

### On a Vita Slim

The user's PS Vita Slim (PCH-2000), firmware 3.65 with HENkaku Ensō, on the
local network (the address is in the session's notes, not here). Set up in this
session:

- vitacompanion 1.11 (user plugin under `*main`, kernel plugin under `*KERNEL`
  in `ur0:tai/config.txt`; the old config is `ur0:tai/config.txt.bak-opengoal`):
  FTP on 1337, commands on 1338. `mise run vita:hw` drives it: install (unpacks
  the VPK, uploads and `promote`s it), launch, quit, run, put-dir (retries
  dropped connections), progress, get (keeps the last copy if the Vita dies
  mid-download), rm (folders too), cmd. Install one app at a time and wait for
  it: two promotes close together hung the shell's installer, which took a hard
  reset and lost the apps installed before it.
- Storage: an SD2Vita with a 64 GB microSD as `ux0` (TexFAT, formatted with
  VitaDeploy; YAMT 4.0 full with its helper). vitacompanion's FTP can't list
  `ux0:`'s root (550) but everything below it works. VitaDeploy and YAMT
  Installer stay on the built-in storage as a fallback (ux0 = Default in
  Settings → Devices → Storage Devices).
- On `ux0`: VitaShell 2.02, iTLS-Enso (installed and applied), Jak 1's runtime
  (`OGVT00010`) and its full data bundle (all six voice languages, 1.55 GB) in
  `ux0:data/opengoal`. `libshacccg.suprx` is in `ur0:data`. PSVshell is
  installed and not overclocking; SELECT + UP shows its FPS overlay.
- Screen off pauses the game (its clock stopped for the minutes the screen was
  off), so keep it on during runs.

What the hardware showed that Vita3K didn't:

| What                | On the Vita                                                                                                                                                                                                                                                                                                                                                                                             |
| ------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| bench.vpk (444 MHz) | All checks pass, digests equal to Vita3K's. TOTAL ns: C 172416, LLVM 111441 (0.65 of C), C gpr32 154289, LLVM gpr32 65774. 32-bit GPRs make LLVM's code 0.59 of the time; in Vita3K they made it 1.35 times slower, so Vita3K's timing can't decide speed questions. About 15 times slower than Vita3K on a Mac mini.                                                                                   |
| Memory              | 153 MB of main memory free at start against Vita3K's 181: a Vita charges the app's own code (22 MB for Jak 1) and system modules to its budget. GOAL memory's 64 MB didn't fit (37 MB free). Fixed in 6bbcd57b0: 22 MB of vitaGL's main pool moved to its physically contiguous pool, newlib's heap 168 MB; 11 MB left after GOAL memory.                                                               |
| Stacks              | The kernel kills the app (stop reason 0x10006) when it's entered (a system call or a page fault) with sp outside the thread's stack bounds, which SceLibKernel keeps at TPIDRURO - 2040 (high) and - 2036 (low). The IOP's libco coroutines and GOAL code's stacks are outside them. Fixed in 6bbcd57b0 (libco's switch, `vita::allow_stack_range`); `vita/costack` (OGVT00006) shows it.               |
| Shaders             | The first start compiles every shader on the Vita (a vitaGL logo spins; a minute to several), cached in `ux0:data/opengoal/shader-cache` after. Next: ship them compiled.                                                                                                                                                                                                                               |
| Title               | `[perf]`: about 51 game frames and 51 frames shown per second (the new "shown" field, from vitaGL's display callback), 18 ms of render thread time a frame, 26 ms from submit to shown. The user found it "super slow" by eye; whether that's choppiness or slow motion is open.                                                                                                                        |
| village1            | Loads (tie tree 6.1 MB, merc 3.1 MB), shows 16 to 20 frames a second while loading, then game frames take about 250 ms each and the GPU crashes within seconds. Every run since 6bbcd57b0 (five runs, with and without 7049cbe03's 16-bit index fix, shrub off, ocean off, the draw checker on). GPU crash dumps (`ux0:data/psp2core-*-GPUCRASH.psp2dmp`) hold undocumented SGX registers; not decoded. |

Crash dumps: `vita-parse-core` (xyzz, Python 3.9 with `pyelftools==0.24`,
VitaSDK's `bin` on PATH) reads CPU crash dumps against
`out/build/Release-vita/game/gk`; the module's load address changes from run to
run, so take "gk@1 + offset" and symbolize `0x81000000 + offset` with
`arm-vita-eabi-addr2line`.

### The Vita runtime in Vita3K

Method: `mise run vita:boot --place <point>` and `mise run vita:suite` on an
M-series Mac mini (Vita3K build 4477; times from the scripts, Vita3K's own
startup included), the runtime built from goal2c's LLVM IR.

| Check                                         | Result                                                    |
| --------------------------------------------- | --------------------------------------------------------- |
| Boot to the title (`GAMEPLAY: enter title`)   | 5 s (12 s on a heavily loaded machine)                    |
| `start training-start`, `level` answers       | `training`, `target-stance` after 11 s                    |
| `start misty-start` (was a heap overrun)      | `misty`, `target-stance` after 13 s, 3 runs of 3          |
| `vita:suite`: 74 continue points, one session | 74 pass in 977 s; level active 3 s after `start` (72)     |
| `vita:suite` after Jak 2's merge              | 74 pass in 1017 s, one session                            |
| Asserts, overruns, invalid accesses there     | 0                                                         |
| Calls to function objects without native code | 0                                                         |
| Main memory left (extended mode)              | 13 MB after GOAL memory (64), heap (280), vitaGL (8)      |
| VPK, with the renderer and its shaders        | 12.6 MB (was 11.8 before goal2c kept the return register) |
| Building the IR for ARMv7 (518 files, -O2)    | 39 s at -j6 (the C with gcc: about 3.5 min)               |

The 3 s are the suite's minimum wait before it accepts an active level (a place
in the level already loaded is a new start too); the first place, and
`finalboss-start` after the citadel, took 8 to 11 s. Earlier suite runs failed
`village1-demo-convo` (the player is inside misty's bounds there; the check now
accepts either level a continue point loads) and twice stopped without an error
(Next, item 2). On `vita/polish` after `vita/port`'s Jak 2 suite and shrub
pieces were merged in (session 3): 74 of 74 in 976 s, one Vita3K session, with
another Vita3K running beside it the whole time. Session 4 (shrubs drawn once
and culled): 74 of 74 in 979 s, with a `vita:play` beside it.

### Replays: the Vita against the desktop

Method: `vita/scripts/vita-replay.py` (`mise run vita:replay-check`). The
desktop's reference is mixed mode's run in `goal2c-mixed.py --steps check`, with
gk built with `OG_NO_FP_CONTRACT`; both runs deterministic with
`GOAL2C_FLUSH_DENORMALS`, `GOAL2C_SCRUB_STACK` and a fresh user folder. Frames
from boot to the end, each frame's game-state and DMA hashes compared.

| Replay                                      | Frames | Game state             | DMA chain             | Vita3K |
| ------------------------------------------- | -----: | ---------------------- | --------------------- | -----: |
| `training-start`, goal2c-route, 60 s        |   4203 | all equal              | all equal             |   24 s |
| `misty-start`, goal2c-route, 60 s           |   4203 | all equal              | all equal             |      - |
| `village1-hut`, goal2c-route, 60 s          |   4203 | all equal              | all equal             |      - |
| jak-vita's recording from boot, 180 s       |  10801 | all equal              | 1 frame differs, 1662 |  105 s |
| `training-start`, 30 s, plain desktop build |   2403 | 1418 differ, first 967 | 2376 differ           |   16 s |
| After M2: `training-start`, 60 s            |   4203 | all equal              | all equal             |   53 s |
| After M2: `village1-hut`, 60 s              |   4203 | all equal              | all equal             |   93 s |
| After M2: `ogre-start` (Klaww), 60 s        |   4203 | all equal              | all equal             |   61 s |
| After M2: `jungle-tower` (jungleb), 60 s    |   4203 | all equal              | all equal             |  115 s |
| After M2: `finalboss-fight`, 60 s           |   4203 | all equal              | all equal             |   83 s |
| With Jak 2's merge: `training-start`, 60 s  |   4203 | all equal              | all equal             |   63 s |
| With Jak 2's merge: `village1-hut`, 60 s    |   4203 | all equal              | all equal             |   41 s |
| With Jak 2's merge: `ogre-start`, 60 s      |   4203 | all equal              | all equal             |  111 s |
| With Jak 2's merge: `finalboss-fight`, 60 s |   4203 | all equal              | all equal             |   57 s |
| Session 3: `training-start`, 60 s           |   4203 | all equal              | all equal             |   25 s |
| Session 3: `ogre-start` (Klaww), 60 s       |   4203 | all equal              | all equal             |   39 s |
| Session 3: `finalboss-fight`, 60 s          |   4203 | all equal              | all equal             |   25 s |
| Session 4: `training-start`, 60 s           |   4203 | all equal              | all equal             |   25 s |
| Session 4: `ogre-start` (Klaww), 60 s       |   4203 | all equal              | all equal             |   37 s |
| Session 4: `finalboss-fight`, 60 s          |   4203 | all equal              | all equal             |   27 s |

The "after M2" rows ran on `vita/polish` with goal2c-route after the renderer,
platform and playable merges (and the level jump's fix), the "with Jak 2's
merge" rows after `vita/port`'s Jak 2 work (goal2c's copy of the return
register) was merged into it, with the renderer fixes below, and the "session 3"
rows after `vita/port`'s Jak 2 suite and shrub pieces were merged in, with the
command channel's `walk`; Vita3K's column is real time for the whole run. The
bosses there wait for Jak, so the fights themselves aren't in those frames. The
drift row is the drift without the float settings (denormals already flushed):
from frame 967 Jak's velocity differs by about 6 units in the last place, from
the desktop mips2c code's fused multiply-adds. Before that, with denormals kept,
frame 0 already differed (`*math-camera*` holds a denormal the Vita reads as
-0). The one DMA frame of the recording isn't explained yet (the game state is
equal there). Vita3K runs the game headless at about 3 times real time.

### Audio, input and saves in Vita3K

Method: `mise run vita:platform` (`vita/scripts/vita-platform.py`) on an
M-series Mac mini, Vita3K build 4477, the runtime built from goal2c's LLVM IR.
Audio: 45 s from boot without a display at 60 frames a second
(`--headless-fps 60`), twice from the desktop's `gk` and once from the Vita
runtime (`--audio-dump`), compared over 30 s from the title's music, aligned on
its start and then by cross-correlation (`audio-compare.py`). Those 30 s hold
the title's music, the Naughty Dog and logo intros (VAG streams from
`VAGWAD.ENG`) and the title's sound effects. The long-term spectrum is each of
40 bands' energy over the 30 s.

| Audio, the title's first 30 s           | Desktop against desktop | Desktop against Vita   |
| --------------------------------------- | ----------------------- | ---------------------- |
| Level (dBFS)                            | -29.33 and -29.33       | -29.33 and -29.33      |
| Long-term spectrum correlation          | 1.0000                  | 1.0000                 |
| Long-term spectrum difference           | 0.01 to 0.04 dB         | 0.01 to 0.05 dB        |
| Spectrum correlation, 21 ms frames      | 0.970 to 0.991          | 0.886 to 0.953         |
| Sounds started, first run               | 100 and 114, 95 matched | 100 and 96, 89 matched |
| Streams `NDINTRO`, `LOINTRO`, first run | 0.35 s, 15.74 s         | 0.27 s, 15.75 s        |

Three runs of the whole check; where a cell has one number, every run gave it.
Sounds match when the same bank and sound start within 1 s. Without
`--headless-fps` the game runs as fast as it can (200 to 270 frames a second in
Vita3K, more on the desktop) and the title's intro is cut short at a rate that
depends on the machine: the long-term spectra then differ by 1.5 to 6.7 dB.

| Input and saves                       | Result                                                    |
| ------------------------------------- | --------------------------------------------------------- |
| Left stick forward for 120 frames     | Jak moves 19.0 m (to the same spot in every run)          |
| x for 30 frames                       | `target-jump`, Jak rises 3.48 m, lands                    |
| Game frames a second, headless        | 200 to 270 (nothing paces the game without a display)     |
| Save at `village1-hut` (fresh card)   | `bank0.bin` 71680 bytes, the PS2 game's size              |
| Restart, `'restore` from the title    | `village1`, `target-stance` 3 s later                     |
| `'restore` from the title, empty card | stays at the title (`target-title-wait`)                  |
| `ctrl`: shoulders, touch quarters     | L1, R1; L2, R2 (upper), L3, R3 (lower), as `padread`      |
| `ctrl`: left stick forward, 120       | Jak moves 18.3 to 19.4 m (from where the checks left him) |
| Settings, `hinttitles?` flipped       | found and loaded on the next boot, written back flipped   |

### Renderer replay (Geyser Rock, frame 1400)

Method: `mise run vita:replay` (deterministic jump to `training-start`, capture
of frame 1400). `render-replay` at the game's settings (1280x720, 4x MSAA)
against the game's own screenshot: mean difference 0, identical. In Vita3K: the
app's heap holds 73 MB after the renderer starts (148 MB before the debug
buckets' batches shrank on the Vita), 114 MB with the capture (its addresses
span 42 MB for 350 KB of data), 251 MB with Geyser Rock's level loaded and
unpacked. The app uses a 276 MB heap and a 40 MB vitaGL RAM pool in extended
mode. Compiling every shader takes about 60 s in Vita3K.

Sandover (`--place village1-hut --frame 1400`, DXT5 textures, only LOD 0): mean
4.32, PSNR 26.0 dB, 3.2% of pixels over 32 off (Geyser Rock with the same code:
mean 6.27, PSNR 25.7 dB, 3.7% over 32). There `render-replay` against the game's
own screenshot isn't exact (mean 0.68, PSNR 33.2 dB): tie's wind sways palm
fronds from state the renderer keeps across frames, which a capture doesn't
hold.

Vita3K 4477 against `render-replay` at 960x544 without MSAA, screenshot after
the app drew the frame 30 times (`report.json`; mean difference per channel out
of 255, PSNR, share of pixels off by more than 32):

| Drawn (`--only`) | Mean | PSNR    | > 32  |
| ---------------- | ---- | ------- | ----- |
| Everything       | 4.08 | 29.4 dB | 2.3%  |
| tfrag            | 2.61 | 32.7 dB | 1.1%  |
| tie              | 1.72 | 32.9 dB | 0.96% |
| shrub            | 0.97 | 31.7 dB | 0.88% |
| merc             | 0.06 | 49.5 dB | 0.02% |
| sprite           | 0.01 | 54.8 dB | 0.01% |
| ocean            | 0.65 | 39.6 dB | 0.02% |
| other (sky)      | 0.01 | 68.6 dB | 0%    |

The differences are spread over textured surfaces (texture filtering), not
missing geometry. Vita3K's frame rate (311 frames in 20 s for everything) isn't
a Vita's. After merging into `vita/port` (whose `bones.gc` zeroes blerc weights,
so the capture isn't the same frame byte for byte), the same task gives mean
4.17, PSNR 28.7 dB and 2.4% over 32 for everything; `render-replay` still
matches the game's own screenshot exactly.

### Renderer memory (Vita3K)

Method: `render-replay --memory out/jak1/fr3/<level>.fr3` on the desktop (what
the loader holds once a level is read and unpacked), and the game runtime's
`[vita] memory` lines (`jak1.log`, after each level's upload) and the replay
app's, in Vita3K 4477.

| fr3 (MB)                          | GAME      | training   | village1    |
| --------------------------------- | --------- | ---------- | ----------- |
| file / decompressed               | 1.0 / 5.5 | 7.1 / 24.8 | 10.9 / 35.0 |
| textures RGBA8, with mipmaps      | 5.9       | 11.9       | 14.0        |
| the same as DXT (with mipmaps)    | 1.3       | 2.2        | 2.3         |
| tie unpacked (vertices + indices) | 0         | 46.3       | 53.8        |
| of which LOD 0                    | 0         | 14.6       | 17.6        |
| tfrag, shrub unpacked             | 0         | 5.8        | 10.6        |

Tie, 32 bytes a vertex with every instance baked in, is most of a level, and
only one of its four levels of detail is drawn. On the Vita the loader keeps
only the drawn LOD, unpacks tie trees one at a time as it uploads them, frees
uploaded vertices, and makes level textures DXT5 (vitaGL compresses each mip
level as it's given). The replay app at Geyser Rock went from 227 MB of heap to
122 MB with them; at Sandover it's 134 MB.

In the game runtime: newlib's heap holds 31 MB before the renderer, 79 MB after
it's made (its CPU-side buffers), 90 MB at the title, 124-138 MB with Sandover
and 164-186 MB with Geyser Rock too. The renderer's own buffers: 33 MB of
per-frame (stream) buffers, most from `sprite` (8.4 MB), `debug` and `subtitle`
(6.8 MB), `Generic2` (6.5 MB at 150,000 vertices, 21 MB at the desktop's
500,000) and the ocean (5.6 MB). Since every draw hands its buffer the data
again, on `vita/polish` they get no storage until they draw: 5 MB at the
renderer's start instead of 29 MB of video memory, and the debug and subtitle
batches, which seldom draw, hold none. With both levels, vitaGL holds 62 MB of
static buffers and 16 MB of textures (first levels): its 96 MB video memory pool
takes about 36-56 MB of buffers, and the rest goes to its main memory pool or
newlib's heap. GOAL memory is 64 MB on the Vita (retail Jak 1's global heap ends
at 63 MB): with 128 MB there was no room for the renderer.

DXT costs about 2.4 dB of PSNR in the replay (Geyser Rock 28.7 to 26.3 dB).

### The game with the display (Vita3K)

`vita:boot --place <point>` (Vita3K 4477, shader cache warm), after the fr3 read
fix:

| Place            | Result                                                 |
| ---------------- | ------------------------------------------------------ |
| title            | draws; boot to the title 7 s                           |
| `training-start` | play at 15 s, 0 OpenGL errors, 5 of 5 runs             |
| `village1-hut`   | play at 15 s, 0 OpenGL errors, 5 of 6 runs (beach too) |
| `beach-start`    | play at 15 s, 0 OpenGL errors, 1 of 1 run              |
| `jungle-start`   | play at 15 s, 0 OpenGL errors, 1 of 1 run              |
| `misty-start`    | play at 15 s, 0 OpenGL errors, 1 of 1 run              |
| `village2-start` | play at 15 s, 0 OpenGL errors, 1 of 1 run              |
| `firecanyon-end` | play at 15 s, 0 OpenGL errors, 1 of 1 run              |
| `sunken-start`   | play at 15 s, 0 OpenGL errors, 1 of 1 run              |

The last three first failed: starting there from the title made the renderer
load village2 and firecanyon or sunken while Sandover and the title were still
loaded, and the heap ran out (a 20 MB allocation for firecanyon failed with 241
of 252 MB used). The loader now unloads the levels the game no longer wants
before it loads another (Loader.cpp, `__vita__`); with that, firecanyon's upload
ends at 182 MB of heap. The screenshots (`vita:boot`'s `screenshot.png`) look
right: lava, fog, the ocean, water, eco sprites, Jak's shadow.

The sixth `village1-hut` run's check found the title screen's Jak 6 s after
`start` and stopped (the screenshot shows the title); `vita:boot` now waits for
a target state other than the title's, and it hasn't happened since.

`vita:frame --place <point> --frame 1400`: the Vita's frame 1400 against
`render-replay` at 960x544 of the same frame, from the Vita's own capture (the
renderers alone) and from the desktop game's capture (deterministic runs, same
jump). The last column compares the two captures, both drawn on the desktop: how
far the Vita's game code built a different frame.

| Place            | Vita vs. its frame on desktop | Vita vs. desktop game's frame | the two frames |
| ---------------- | ----------------------------- | ----------------------------- | -------------- |
| `training-start` | mean 6.16, PSNR 26.3 dB       | mean 6.68, PSNR 24.9 dB       | 30.5 dB        |
| `village1-hut`   | mean 4.44, PSNR 25.9 dB       | mean 5.35, PSNR 24.5 dB       | 29.3 dB        |

Two runs of each differed by up to 0.4 dB. The views match (`vita.png` and
`desktop.png` in `out/vita/frame/<place>-1400/`). The rest is DXT textures (2.4
dB in the replay app), texture filtering, fine cracks between background
polygons that the desktop doesn't have (pink and black lines on the ground,
clearest at Geyser Rock), and small details: a patch of sky through the trees,
grass.

After the fixes on `vita/polish` (DXT mipmaps stop at 4x4, etie's normals read):

| Place            | Vita vs. its frame on desktop | Vita vs. desktop game's frame | the two frames |
| ---------------- | ----------------------------- | ----------------------------- | -------------- |
| `training-start` | mean 5.29, PSNR 28.8 dB       | mean 12.7, PSNR 22.5 dB       | 23.8 dB        |
| `village1-hut`   | mean 3.91, PSNR 27.1 dB       | mean 5.34, PSNR 25.3 dB       | 29.9 dB        |

The cracks were mipmaps: vitaGL compresses whole 4x4 blocks and wrote nothing
for a texture's 2x2 and 1x1 levels, so the GPU sampled stale memory wherever it
picked the smallest level, as it does along polygon edges where texture
coordinates jump. The chests' metal is grey now: etie's envmap read a normal of
zero (its 10-bit attribute was left out), the same texel for every pixel. At
Geyser Rock the two games' frames differ more than before (23.8 dB, the camera a
little further into its pan): with the display, a deterministic run's frame N
depends on how fast the renderer's loader read the level, which isn't the same
on the two machines. Where the camera stands still (Sandover) the frames still
match.

### Every level (Vita3K, `vita:walk`)

`vita:walk` on `vita/polish` after Jak 2's merge and the renderer fixes below:
`vita:frame` at frame 1600 at the first continue point of each level, Vita3K
4477, warm shader cache. "Mean", "PSNR" and "> 32" compare the Vita's frame with
the desktop game's frame N; "renderers alone" compares it with the Vita's own
capture drawn by `render-replay`, the number that judges the renderer. The
sheet, desktop left and Vita right, is `out/vita/walk/sheet.png`. Every place
drew its frame with no OpenGL errors. `robocave-start` ran again after Vita3K
lost its Vulkan device in the walk (Next, item 3). The column before is the
first walk's renderers alone.

| Place              |  Mean |     PSNR |  > 32 | Renderers alone | Before | Vita3K |
| ------------------ | ----: | -------: | ----: | --------------: | -----: | -----: |
| `training-start`   |   6.6 |  25.8 dB |  4.5% |        28.32 dB |   28.3 |   40 s |
| `village1-hut`     |   5.7 | 23.76 dB |  4.2% |        27.63 dB |  28.39 |   44 s |
| `beach-start`      |   3.3 | 29.26 dB |  1.3% |        32.87 dB |  30.97 |   41 s |
| `jungle-start`     |   5.8 | 24.41 dB |  4.5% |        26.47 dB |  26.46 |   43 s |
| `jungle-tower`     |   2.8 | 30.64 dB |  1.0% |        36.47 dB |  36.48 |   39 s |
| `misty-start`      |   3.7 | 28.45 dB |  1.5% |        35.15 dB |  35.19 |   41 s |
| `firecanyon-start` |   3.9 | 28.82 dB |  1.7% |        31.58 dB |  31.39 |   40 s |
| `village2-start`   |   3.3 | 29.99 dB |  1.5% |        33.02 dB |  26.30 |   45 s |
| `sunken-start`     |   2.5 | 32.47 dB |  0.7% |        39.93 dB |  39.96 |   39 s |
| `sunkenb-start`    |   5.2 | 22.72 dB |  5.9% |        39.04 dB |  39.17 |   43 s |
| `swamp-start`      |   2.3 | 32.16 dB |  1.3% |        36.84 dB |  27.35 |   48 s |
| `rolling-start`    |   4.5 | 28.34 dB |  3.3% |        30.29 dB |  15.02 |   47 s |
| `ogre-start`       |   5.4 | 24.75 dB |  6.0% |        34.21 dB |  19.62 |   53 s |
| `village3-start`   |   7.5 | 23.38 dB |  9.9% |        37.05 dB |  36.98 |   39 s |
| `snow-start`       | 118.4 |  5.44 dB | 86.8% |        36.48 dB |  21.35 |   42 s |
| `maincave-start`   |   2.1 | 31.77 dB |  0.9% |        38.99 dB |  39.08 |   41 s |
| `darkcave-start`   |   1.8 | 34.02 dB |  0.7% |        40.93 dB |  40.93 |   40 s |
| `robocave-start`   |   2.3 | 29.56 dB |  2.3% |        36.15 dB |  36.54 |   48 s |
| `lavatube-start`   |  10.8 | 23.33 dB | 11.4% |        32.96 dB |  32.95 |   41 s |
| `citadel-start`    |  28.8 | 13.54 dB | 42.7% |        37.82 dB |  15.90 |   43 s |
| `finalboss-start`  |   2.5 | 32.47 dB |  1.1% |        43.96 dB |  43.96 |   47 s |
| `demo-start`       |  84.7 |   7.8 dB | 92.9% |          7.8 dB |    7.8 |   39 s |
| `title-start`      |   0.2 | 36.29 dB |  0.1% |        37.05 dB |  37.05 |   38 s |

After `vita/port`'s Jak 2 suite and shrub pieces were merged in (session 3),
same method, the sheet in `out/vita/walk/sheet.png` again: every place drew its
frame with no OpenGL errors, and the renderers alone matched session 2's within
0.6 dB at 20 of the 23 places. Three got worse:

| Place         | Renderers alone | Session 2 | What the Vita's frame shows                                    |
| ------------- | --------------: | --------: | -------------------------------------------------------------- |
| `ogre-start`  |         24.6 dB |  34.21 dB | Klaww missing again; Vita3K skipped 698 draws (vertex ring)    |
| `swamp-start` |        29.48 dB |  36.84 dB | a plant on the rocks missing; 858 skipped draws                |
| `snow-start`  |  11.83, 2.37 dB |  36.48 dB | black in both runs; its capture, drawn on the desktop, is rock |

At `ogre-start`, `shrub` alone and every other kind together each skip no draw,
so it's the sum: the vertex ring fills again with the shrub trees drawn piece by
piece (each piece's segments lowered into batches of their own). At `snow-start`
the Vita's camera at frame 1600 is against a rock (the game with the display
isn't the same frame as the desktop's, as above), and the Vita drew black where
the desktop draws that rock (Next, item 13).

Session 4, after the shrub fix (shrubs drawn once and culled by instance group)
and `vita/port`'s trees in 1 MB pieces, same method; "skipped" is the draws
Vita3K skipped because its vertex ring was full, now in `walk.md`. All 23 drew
their frame with no OpenGL errors and no skipped draws:

| Place              |  Mean |     PSNR | Renderers alone | Session 3 | Skipped |
| ------------------ | ----: | -------: | --------------: | --------: | ------: |
| `training-start`   |   6.3 | 26.64 dB |        28.32 dB |     28.32 |       0 |
| `village1-hut`     |   5.7 | 23.81 dB |        27.67 dB |     27.66 |       0 |
| `beach-start`      |   6.0 | 27.33 dB |        32.72 dB |     32.75 |       0 |
| `jungle-start`     |   6.0 | 24.18 dB |        26.46 dB |     26.46 |       0 |
| `jungle-tower`     |   2.7 | 30.87 dB |        36.48 dB |     36.47 |       0 |
| `misty-start`      |   3.3 | 29.91 dB |        35.18 dB |     35.20 |       0 |
| `firecanyon-start` |   4.5 | 27.86 dB |        30.71 dB |     31.42 |       0 |
| `village2-start`   |   3.4 | 29.93 dB |        32.92 dB |     32.56 |       0 |
| `sunken-start`     |   2.0 | 33.98 dB |        39.88 dB |     39.89 |       0 |
| `sunkenb-start`    |   6.4 | 22.35 dB |        39.27 dB |     39.05 |       0 |
| `swamp-start`      |   2.4 | 31.85 dB |        36.85 dB |     29.48 |       0 |
| `rolling-start`    |   4.4 | 28.66 dB |        30.30 dB |     29.90 |       0 |
| `ogre-start`       |   5.6 | 24.68 dB |        34.14 dB |     24.60 |       0 |
| `village3-start`   |   7.0 | 23.98 dB |        36.99 dB |     36.78 |       0 |
| `snow-start`       | 113.0 |  5.60 dB |        38.17 dB |      2.37 |       0 |
| `maincave-start`   |   2.1 | 31.74 dB |        39.02 dB |     38.99 |       0 |
| `darkcave-start`   |   1.7 | 34.55 dB |        40.93 dB |     40.94 |       0 |
| `robocave-start`   |   2.3 | 29.68 dB |        36.65 dB |     36.11 |       0 |
| `lavatube-start`   |   8.9 | 24.13 dB |        32.96 dB |     32.98 |       0 |
| `citadel-start`    |  28.7 | 13.46 dB |        38.23 dB |     38.39 |       0 |
| `finalboss-start`  |   1.8 | 35.37 dB |        43.95 dB |     43.97 |       0 |
| `demo-start`       |  84.7 |  7.80 dB |         7.80 dB |      7.80 |       0 |
| `title-start`      |   1.6 | 23.56 dB |        36.05 dB |     37.05 |       0 |

The regression came from `vita/port`'s shrub pieces: after `draw_vita()` the
desktop's `glMultiDrawElements` still ran, with offsets into the tree's original
index list, against the Vita's sorted, piece-local one. With
`OG_VITA_COPY_STATS=1` (what each renderer makes Vita3K copy a frame) Klaww's
frame copied 370 MB against Vita3K's ring of at most 256 MB, shrubs 228 MB of
it. Drawing them once and culling instance groups out of view: 200 MB (tie 116
MB, of which 51 MB are vertices its draws name; shrubs 61 MB). `snow-start` no
longer draws black; its frame N still isn't the desktop's (the Vita's camera
looks down at Jak from high up; its log loads the sage's village3 introduction
scene just before), so only the renderers-alone number judges it.
`title-start`'s game frame differs more from the desktop's than before (23.6 dB)
while its renderers alone stay at 36 dB.

What the first walk found, and why:

- Klaww, a snow lurker, shrubs, shadows, Rolling Hills' ruins and parts of the
  citadel weren't drawn: Vita3K skipped 170 to 180 draws a frame ("The vertex
  ring is full of work not submitted yet, skipping the draw"). Without memory
  mapping it copies each draw's vertices, from the stream's start to the draw's
  highest index, into a 64 MB ring per scene, and the 16-bit batches spanned up
  to 65536 vertices. Vita3K's memory card now sets `OG_VITA_BATCH_SPAN=1023`
  (`emulator-env.txt`): 0 skipped draws at Rolling Hills, 3000 batches a frame
  instead of 500 (a Vita keeps 65535).
- The lime green sky at Rock Village and the mountain pass (orange or black in
  other runs): the distort sprites copy the frame so far with a mid-frame
  `glBlitFramebuffer` from the render FBO, and so did the glow probes' depth
  copy (vitaGL's blit copies color whatever the mask); in Vita3K what was drawn
  before it went missing where nothing covered it later. Distort sprites are off
  on the Vita and glows unoccluded (Next, item 9).
- Whole black frames (Rolling Hills in the first walk, Fire Canyon and Snowy
  Mountain once each later, and `OG_RENDER_ONLY=tfrag` at Rolling Hills in most
  runs): the screenshot frame made a new render FBO (the run drew at 640x480
  until then) and showed it in the same frame. A screenshotting run now draws
  every frame at 960x544 and keeps its FBO: Fire Canyon 3 of 3 runs, tfrag alone
  at Rolling Hills 39.3 dB.
- The remaining "frame" differences (snow, citadel, sunkenb, village3, lavatube:
  renderers alone 33 to 44 dB) are the two games' frame N, not the renderer.
  `demo-start` (7.8 dB) lacks the controls screen's texture in `render-replay`
  (its placeholder checkerboard), not on the Vita.

Session 5, after merc's bone ring and sprite's one-size storage (031ccd86e),
same method (`walk.md` and `sheet.png` remade): 22 of the 23 places are within
0.7 dB of session 4 on the renderers-alone measure (title-start 36.05 to 37.05),
no OpenGL errors, no skipped draws. `snow-start` drew black in 3 of 3 runs (2.37
dB) while its own capture drawn on the desktop shows the snow field: a Vita
renderer defect again (Next, item 13). It isn't merc's or sprite's change: the
same black frame with each reverted. With `OG_RENDER_ONLY` set to `tfrag`,
`sprite` or `merc` alone the frame draws (18.7, 27.3 dB and identical). Not
found yet; session 4's frame there was a different camera view.

Session 6, the same build, same method, with `vita-walk.py` redrawing a place
whose frame the game itself blacked out: all 23 drew with no OpenGL errors and
no skipped draws, and the renderers alone are within 0.6 dB of session 5 at the
22 places drawn at frame 1600. `snow-start`'s frame 1600 was black again (in 2
of 2 runs this session): its capture's display alpha is 0, a continue's fade in
the Vita's game (Next, item 13), so it was drawn at 2400.
`out/vita/walk/sheet.png` and `walk.md` are this run's.

| Place              | Frame | Mean |     PSNR | Renderers alone | Skipped |
| ------------------ | ----: | ---: | -------: | --------------: | ------: |
| `training-start`   |  1600 |  6.6 | 25.80 dB |        28.32 dB |       0 |
| `village1-hut`     |  1600 |  5.7 | 23.78 dB |        27.59 dB |       0 |
| `beach-start`      |  1600 |  3.3 | 29.37 dB |        32.87 dB |       0 |
| `jungle-start`     |  1600 |  5.8 | 24.37 dB |        26.47 dB |       0 |
| `jungle-tower`     |  1600 |  2.8 | 30.58 dB |        36.48 dB |       0 |
| `misty-start`      |  1600 |  3.5 | 29.43 dB |        35.21 dB |       0 |
| `firecanyon-start` |  1600 |  4.1 | 28.23 dB |        31.33 dB |       0 |
| `village2-start`   |  1600 |  3.4 | 29.89 dB |        33.02 dB |       0 |
| `sunken-start`     |  1600 |  2.3 | 33.16 dB |        40.00 dB |       0 |
| `sunkenb-start`    |  1600 |  5.2 | 22.69 dB |        39.12 dB |       0 |
| `swamp-start`      |  1600 |  2.3 | 32.16 dB |        36.84 dB |       0 |
| `rolling-start`    |  1600 |  4.5 | 28.34 dB |        30.29 dB |       0 |
| `ogre-start`       |  1600 |  5.3 | 24.92 dB |        34.15 dB |       0 |
| `village3-start`   |  1600 |  6.7 | 24.28 dB |        36.76 dB |       0 |
| `snow-start`       |  2400 | 43.7 | 11.08 dB |        37.99 dB |       0 |
| `maincave-start`   |  1600 |  2.1 | 32.31 dB |        39.00 dB |       0 |
| `darkcave-start`   |  1600 |  1.7 | 34.93 dB |        40.94 dB |       0 |
| `robocave-start`   |  1600 |  2.3 | 29.73 dB |        36.66 dB |       0 |
| `lavatube-start`   |  1600 |  8.9 | 24.13 dB |        32.96 dB |       0 |
| `citadel-start`    |  1600 | 27.7 | 13.78 dB |        38.14 dB |       0 |
| `finalboss-start`  |  1600 |  1.6 | 35.83 dB |        43.97 dB |       0 |
| `demo-start`       |  1600 | 84.7 |  7.80 dB |         7.80 dB |       0 |
| `title-start`      |  1600 |  0.2 | 36.51 dB |        37.05 dB |       0 |

Session 7, the level heap's build (above, "Long sessions"), same method: all 23
drew with no OpenGL errors and no skipped draws, and the renderers alone are
within 0.4 dB of session 6 except at `beach-start` (30.96 dB; 32.87 in session 6
and 30.97 in the first walk: it moves between the two). `snow-start`'s frame
1600 wasn't blacked out this time (display alpha 1) but is still on the way
there: the Vita's frame shows village3's lava and the gondola while the
desktop's is the snow field (loads take longer on the Vita), so the Vita against
the desktop is 5.6 dB there while the renderers alone are 37.86 dB.
`out/vita/walk/sheet.png` and `walk.md` are this run's.

Session 8, the trees in 4 MB pieces and the 40 MB vitaGL pool (cd2b61bc9 and
after), same method: all 23 drew with no OpenGL errors and no skipped draws, and
the renderers alone are within 0.2 dB of session 7 except at `robocave-start`
(36.15 dB against 36.65; 36.15 in an earlier walk too) and `beach-start` (32.88,
which moves between 30.96 and 32.87 from walk to walk). `snow-start` was blacked
out at 1600 and drawn at 2400. `out/vita/walk/sheet.png` and `walk.md` are this
run's; the table replaces session 7's, whose renderers alone are in its own
column.

| Place              | Frame | Mean |     PSNR | Renderers alone | Session 7 | Skipped |
| ------------------ | ----: | ---: | -------: | --------------: | --------: | ------: |
| `training-start`   |  1600 |  6.6 | 25.80 dB |        28.32 dB |     28.32 |       0 |
| `village1-hut`     |  1600 |  5.7 | 23.81 dB |        27.67 dB |     27.67 |       0 |
| `beach-start`      |  1600 |  3.3 | 29.44 dB |        32.88 dB |     30.96 |       0 |
| `jungle-start`     |  1600 |  5.9 | 24.22 dB |        26.46 dB |     26.47 |       0 |
| `jungle-tower`     |  1600 |  2.6 | 31.98 dB |        36.48 dB |     36.47 |       0 |
| `misty-start`      |  1600 |  3.2 | 31.32 dB |        35.15 dB |     35.24 |       0 |
| `firecanyon-start` |  1600 |  4.8 | 26.71 dB |        31.32 dB |     31.38 |       0 |
| `village2-start`   |  1600 |  3.3 | 29.99 dB |        33.02 dB |     32.99 |       0 |
| `sunken-start`     |  1600 |  2.3 | 33.14 dB |        39.97 dB |     39.92 |       0 |
| `sunkenb-start`    |  1600 |  5.2 | 22.70 dB |        39.03 dB |     39.13 |       0 |
| `swamp-start`      |  1600 |  2.3 | 32.16 dB |        36.84 dB |     36.83 |       0 |
| `rolling-start`    |  1600 |  4.6 | 28.28 dB |        30.30 dB |     30.28 |       0 |
| `ogre-start`       |  1600 |  5.3 | 24.89 dB |        34.12 dB |     34.16 |       0 |
| `village3-start`   |  1600 |  6.7 | 24.38 dB |        36.69 dB |     36.88 |       0 |
| `snow-start`       |  2400 | 43.7 | 11.08 dB |        37.99 dB |     37.86 |       0 |
| `maincave-start`   |  1600 |  2.1 | 32.19 dB |        39.00 dB |     39.00 |       0 |
| `darkcave-start`   |  1600 |  1.7 | 34.84 dB |        40.94 dB |     40.94 |       0 |
| `robocave-start`   |  1600 |  2.3 | 29.56 dB |        36.15 dB |     36.65 |       0 |
| `lavatube-start`   |  1600 |  9.5 | 23.58 dB |        32.89 dB |     32.95 |       0 |
| `citadel-start`    |  1600 | 29.3 | 13.26 dB |        38.39 dB |     38.23 |       0 |
| `finalboss-start`  |  1600 |  1.6 | 35.87 dB |        43.94 dB |     43.94 |       0 |
| `demo-start`       |  1600 | 84.7 |  7.80 dB |         7.80 dB |      7.80 |       0 |
| `title-start`      |  1600 |  0.2 | 36.51 dB |        37.05 dB |     37.05 |       0 |

### Playing from boot (Vita3K)

`vita:play`, Vita3K 4477 on an M-series Mac mini, an empty memory card. First
column: a run of 2026-11-29 with the shader cache warm. Second: a check of the
final tree (2edcca9c6) after a clean `vita:runtime` build, in a fresh Vita3K
state folder with a cold shader cache.

| Step                                    | Warm cache | Clean build, cold cache |
| --------------------------------------- | ---------- | ----------------------- |
| title says "press start"                | 31 s       | 34 s                    |
| New Game saved to slot 1, intro starts  | 41 s       | -                       |
| Jak stands at Geyser Rock               | 407 s      | 415 s                   |
| switch down, warp gate up               | 454 s      | -                       |
| Jak stands in Sandover (after cutscene) | 529 s      | 531 s                   |
| saved in Sandover                       | 545 s      | 555 s                   |
| second boot: the save loaded, Sandover  | 49 s       | 59 s                    |

On `vita/polish` (smaller per-frame buffers, dropped levels of detail never
held), warm cache: title 32 s, Geyser Rock 412 s, Sandover 534 s, saved 549 s,
the save loaded 47 s from boot; the heap peaked at 200 of 217 MB (the intro's
second Sandover load) and vitaGL's per-frame buffers held 13 MB at the
renderer's start instead of 29 MB (5 MB in the next build, with the ocean's,
Generic2's and the glow sprites' buffers deferred too). `--start training-start`
reached Sandover 167 s from boot. newlib's heap by level there (used of the
arena, after each upload): title 86 of 87 MB, village1 112 of 128, village1 and
misty 181 of 192, the intro's village1 200 of 217, beach 190 of 238, training
176 of 242. In the clean run the heap peaked at 212 of 237 MB and the phases'
sound was -28 to -42 dBFS; 24 to 62 `sp-launch-particles ... queue is full`
messages per run from the game's particle code (the desktop's goalc build prints
104 over jak-vita's recorded play from boot: the game's own).

After Jak 2's merge and the renderer fixes (Vita3K's batch span, distort sprites
off), warm cache: title 37 s, Geyser Rock 417 s, Sandover 533 s, saved 591 s,
the save loaded 56 s from boot, no OpenGL errors, the heap's peak 197 of 209 MB.

With the training course played by pad (session 3, `vita/port`'s Jak 2 suite
merged in, another Vita3K running beside it): title 31 s, Geyser Rock 402 s, the
course's two cells (the path's and the seven scout flies) in 370 s, Sandover 857
s, saved 871 s, the save loaded 46 s from boot, no OpenGL errors, the heap's
peak 179 of 194 MB in the `[vita] memory` lines (every 1800 frames). The course
alone, from `--start training-start`: 247 s, Sandover at 367 s. The phases'
sound -28 to -47 dBFS. The run logged 6326
`sp-launch-particles ... queue is full` lines, most during the course (the
crates' and flies' effects); the desktop wasn't run over the same path to
compare.

With the precursor door's cell played too (session 4, another Vita3K and the
desktop suite running beside it): title 30 s, Geyser Rock 402 s, the course's
three cells (path, scout flies, door) in 456 s (the vent's leg 140 s, the door's
cell 23 s, back to the switch 116 s), Sandover 945 s, saved 959 s, the save
loaded 46 s from boot, no OpenGL errors, the heap's peak 177 of 191 MB (arena
218 MB at most). The course alone, from `--start training-start`: 533 s,
Sandover at 655 s. 4456 particle "queue is full" lines.

With all four cells played (session 5, the runtime of b0bdd4ee1, before merc's
bone fix): title 31 s, Geyser Rock 410 s, the course in 519 s (the vent's leg
170 s, the door's cell 23 s, the cliff's cell 108 s, down on the blue eco
platform to the switch 11 s), Sandover 1043 s, saved 1057 s, the save loaded 76
s from boot, no OpenGL errors, the heap's peak 177 of 204 MB (boot.log's
heartbeats), 12894 particle "queue is full" lines. The run before it, without
the detour over the thorns at 40 m, died there twice and failed. On the final
build (031ccd86e, merc's and sprite's buffers): title 31 s, Geyser Rock 403 s,
the course in 560 s with all four cells by pad, Sandover 1046 s, saved 1061 s,
the save loaded 45 s from boot, no OpenGL errors, the heap's peak 179 of 203 MB.
Session 6, the same build: title 31 s, Geyser Rock 401 s, the course in 464 s
with all four cells by pad (the vent's leg 144 s, the cliff's cell 106 s),
Sandover 994 s, saved 1008 s, the save loaded 46 s from boot, no OpenGL errors,
the heap's peak 177 of 184 MB in the `[vita] memory` lines (arena 193 MB at
most).

Session 7, the level heap's final build (224 MB heap, 56 MB level heap, the
saved stacks freed on resume): title 30 s, Geyser Rock 401 s, the course in 550
s with all four cells by pad, Sandover 1037 s, saved 1051 s, the save loaded 45
s from boot, no OpenGL errors; newlib's heap at most 144 MB in use of a 164 MB
arena (heartbeats), the level heap's peak 38 of 56 MB. On the build with the
saved-stack collector (Next, item 5) the same run failed 2 of 2 times at the
precursor door's cell, which was never picked up; on the 192 MB build before it,
it passed (course 428 s, Sandover 916 s, heap 117 of 128 MB).

Session 8, the final build (trees in pieces, the process-tree collector, 184 MB
heap and 48 MB vitaGL pool): title 31 s, Geyser Rock 403 s, the course in 576 s
with all four cells by pad, Sandover 1083 s, saved 1097 s, the save loaded 74 s
from boot (the robot check ran beside it), no OpenGL errors; newlib's heap at
most 114 MB in use of a 124 MB arena, the level heap's peak 38 of 56 MB, 1653
saved stacks collected. A run beside the display soak failed at the precursor
door: the game ran slower, Jak's blue eco wore off on the way, and the course
didn't go back to the vent; it does now (71e7831db).

Under pad input at Geyser Rock: a second of left stick moved Jak 9 to 39 m over
four runs (where "forward" points depends on the camera when the intro ends), x
jumped 3.1 to 3.5 m, square ran into an attack. One run's steering pushed Jak
into rocks on the straight way back and never reached the switch; it now walks
back the way he ran, jumping and stepping aside when he doesn't move, and the
next full run passed. The game ran at 40 to 54 frames a second (kernel
dispatches over each minute; Vita3K's speed, not a Vita's). The sound mixer's
output, by phase (RMS): title -28.8 dBFS, menu -48.9, intro -28.0, Geyser Rock
-33.4, the warp -31.9, Sandover -34.4; 9670 sounds and 19 streams started. No
OpenGL errors.

newlib's heap ([vita] memory lines, used of the arena): first frame 85 MB, title
94, village1 126, village1 and misty 193 of 214, the intro's second village1
load 211 of 237, beach 199 of 262, training 187 of 254. The first frame was 121
MB before the DECI2 buffer shrank. Before the loader streamed the decompression
and dropped collision meshes, the training load failed (`std::bad_alloc`, 256 MB
heap) and then a 13 MB vitaGL allocation did.

### Long sessions: newlib's heap (Vita3K)

A driven session at `finalboss-fight` with the display: the robot's blue stage
given its hits again and again, Jak dying in each dark eco bomb and coming back
(`scratch` script, not in the repository), Vita3K 4477. The first row's session
was the robot fight's development (launcher escapes among the deaths), not that
loop. boot.log's heartbeat every 5 s of the runtime's clock gives the heap's
bytes in use and its arena (newlib's sbrk total, which only drops when `free`
trims the top).

| Build                                                    | Heartbeat 19    | 39 or 44   | 59         | 79              | later                                                      |
| -------------------------------------------------------- | --------------- | ---------- | ---------- | --------------- | ---------------------------------------------------------- |
| before (b0bdd4ee1)                                       | 159 of 192 MB   | 160 of 203 | 162 of 219 | 161 of 232      | 279 (the limit) at 139, then the runtime stopped answering |
| merc's bone ring (8b7ccab5f)                             | 158 of 169      | 157 of 177 | 157 of 183 | 158 of 192      | stopped at 80 heartbeats                                   |
| and sprite's one size (031ccd86e without its log change) | 159 of 175 (14) | 160 of 198 | 160 of 204 | 160 of 205 (74) | 211 from 134 to 179                                        |
| final (031ccd86e)                                        | 159 of 174 (14) | 160 of 194 | 160 of 196 | 160 of 198 (74) | 203 from 134 to 179 (the run's end)                        |

In the first run 5838 of the 6248 "heap grew" lines came while merc drew, 512 KB
each; in the last, none came while a renderer drew.

Session 6, the same build (031ccd86e): a 25-minute driven session at
`finalboss-fight` with the display, the whole robot fight's development (every
stage, lurkers shot, bombs escaped and missed, deaths and continues, light eco),
ran out of heap. The arena grew in steps (197 MB at 11 minutes, 225, 241, then
240 for 18 minutes with 161 MB in use, then 260 and 279) and a 2 MB allocation
failed with the largest free block 1.1 MB; the runtime stopped. The last growths
came outside any renderer, 1 KB at a time on one thread (40000005; their caller
symbolizes to `Trie<ReplaceInfo>::Node::insert`, likely code folded with another
function's). The arena's steps weren't matched to game events yet.

Session 7, level loads with the display: `vita:suite --display` runs every
continue point in one Vita3K session (74 level loads, about 16 minutes), and the
soak runs its places three times over (222). Heartbeats give newlib's heap (used
of the arena, at most) and the level heap's peak.

| Build                                                    | Run   | newlib's heap, used of arena | Level heap peak | Result                                                                                                            |
| -------------------------------------------------------- | ----- | ---------------------------- | --------------- | ----------------------------------------------------------------------------------------------------------------- |
| before (031ccd86e, 279 MB heap)                          | suite | 229 of 273 MB                | -               | 74 of 74                                                                                                          |
| level heap 64, vitaGL +40 (176 MB heap)                  | suite | 139 of 165                   | 48 of 64        | 74 of 74                                                                                                          |
| the same                                                 | soak  | -                            | 48              | stopped at `village3-farside`: no 18.6 MB piece for its tie tree                                                  |
| level heap 56, vitaGL +32 (192 MB heap, 93eab0a2f)       | soak  | 157 of 190                   | 49 of 56        | 220 of 222: stopped 14 and 27 minutes into a session (a 3 MB `new`, largest free block 1.5 MB)                    |
| and the saved-stack collector (626f7e9d3, taken out)     | soak  | 157 of 190                   | 49 of 56        | 221 of 222: stopped 13 minutes in (a 1.7 MB `new`, arena 190 of 192); the next session ran 36 minutes             |
| final: level heap 56, vitaGL +0 (224 MB heap, b33ee3ab2) | soak  | 168 of 222                   | 48 of 56        | 220 of 222: stopped 13 and 27 minutes into a session, each on a tie vertex buffer (12.5 to 36.2 MB) with no piece |

Session 8: the trees in 4 MB pieces, then vitaGL's pool. The soak is the same
222 places, `vita-suite.py --display --out out/vita/soak8`, Vita3K 4477.

| Build                                                    | Run   | newlib's heap, used of arena | Level heap peak | Result                                                                                                                                                                 |
| -------------------------------------------------------- | ----- | ---------------------------- | --------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| tie and tfrag pieces, collector, vitaGL +0 (224 MB heap) | soak  | 158 of 223                   | 47 of 56        | stopped at the 60th place, 13 minutes in: 70 MB free but no piece over 832 KB, 38 MB of vitaGL's GPU buffers in the heap (`gpu_alloc_mapped_aligned_for_gpu`); stopped |
| and vitaGL +40 (184 MB heap, cd2b61bc9)                  | soak  | 139 of 175                   | 48 of 56        | 222 of 222 in one session, 2935 s; at most 16 MB of GPU buffers in the heap, the smallest "largest free block" at a load 8 MB; 29,114 saved stacks collected           |
| the same                                                 | suite | -                            | -               | 74 of 74 without the display, 979 s                                                                                                                                    |

Cleanup track: the heap map's table of live blocks, then the font tries and the
profiler's buffer left for their first use (vitaGL +40, 184 MB heap, as session
8). Same 222 places, `--out out/vita/soak3`, with up to three other Vita3K runs
and builds beside it.

| Build                                        | Run  | newlib's heap, used of arena | Level heap peak | Result                                                                    |
| -------------------------------------------- | ---- | ---------------------------- | --------------- | ------------------------------------------------------------------------- |
| live-block heap map (as session 8 otherwise) | soak | 137 of 167                   | 48 of 56        | stopped by hand at 188 of 222 (all passed): 32 MB in use before `main`    |
| and lazy font tries and profiler (333dc3cf8) | soak | 106 of 149                   | 48 of 56        | 222 of 222 in one session, 4431 s; 373 KB in use at `main`, 35 MB of room |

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

### Jak 2

Method: `goal2c-mixed.py --game jak2` and `vita-jumps.py` on the M-series Mac
mini, under heavy load from other jobs (load average 20 to 37), Vita3K
build 4477.

| Check                                                | Result                                                                                                                                             |
| ---------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| Extraction from the ISO (`desktop:extract jak2`)     | about 3 min; out/jak2: iso 4.3 GB, fr3 628 MB, obj 510 MB                                                                                          |
| goal2c, desktop mixed mode (kernel engine levels pc) | 839 objects, 17630 functions, 1 min; library from IR 30 s                                                                                          |
| goal2c for the Vita (every object built)             | 840 objects, 17638 functions and 840 top levels, 1 min                                                                                             |
| `desktop:goal2c-suite --game jak2`                   | 55 of 56 pass, 248829 frames, 553 s; `nest-start` from 1804                                                                                        |
| `desktop:goal2c-suite --game jak2`, session 2        | 55 of 56, 251803 frames, 400 s; `nest-start` from 1804 again                                                                                       |
| Vita VPK (`Release-vita-jak2`, renderer included)    | 17.3 MB (Jak 1's: 12.6 MB)                                                                                                                         |
| Boot to the title in Vita3K, no display              | 6 s; 577 objects linked; 0 calls without native code                                                                                               |
| `vita-jumps.py`: jump, route, 2400 frames from boot  | 52 of 52 in 1802 s: level entered, 0 calls without native code (before the fix of the jump's entry zone, which was past GOAL memory; not rerun)    |
| GOAL memory                                          | 64 MB as Jak 1's: the same 61.5 MB global heap, levels in it                                                                                       |
| With the display: title screen                       | drawn; 4 levels loaded, heap 131 of 216 MB, vitaGL 72 MB pool                                                                                      |
| `vita:boot --place ctysluma-start --audio --walk`    | passes: -42 dBFS at the place, 18.8 m walked, 0 GL errors                                                                                          |
| The same at 10 more places (one run each)            | 8 pass; atoll, strip: no 19 / 30 MB vertex buffer in one piece                                                                                     |
| Jak 1 after this work (same runtime and backend)     | desktop suite 35 of 35; `vita:suite` 74 of 74 in 984 s                                                                                             |
| Jak 1 after the display work (session 2)             | desktop 35 of 35, 271 s; `vita:suite` 74 of 74, 976 s; `vita:play` OK, 0 GL errors                                                                 |
| `desktop:goal2c-suite --game jak2`, session 3        | 56 of 56 after the mammoth fix (251991 frames, 404 s); 57 of 57 with `title-start` (254719 frames, 495 s)                                          |
| Every suite place with the display (session 3)       | 52 places, `vita-boot.py --place P --audio --walk`, one run each: all reach their level, 0 GL errors, 0 buffers without memory; 47 pass all checks |
| The 5 that don't                                     | didn't move: game-start, prison-start (the prison), tombboss-start, palent-start; village1-start -66 dBFS (quiet place?); neither checked further  |
| strip-start, atoll-start with shrubs in 4 MB pieces  | load whole; strip walked 17.4 m (11.7 in the sweep), heap 131 of 192 MB at strip                                                                   |
| Jak 1 after session 3                                | desktop 35 of 35, 320 s; `vita:suite` 74 of 74, 983 s; `vita:play` OK in 541 s to the save, 0 GL errors                                            |
| Session 4, the done checks on 174325c8e              | Jak 2 desktop 57 of 57 (253087 frames, 571 s); Haven City boot OK (-42.6 dBFS, 18.8 m, 0 GL errors); Jak 1 desktop 35 of 35 (395 s)                |
| `vita:suite --game jak2`, no display                 | 53 of 53 in 723 s, one Vita3K run                                                                                                                  |
| `vita:suite --game jak2 --display`, before           | 47 of 53, 7 runtime deaths (`std::bad_alloc`): heap 120-150 MB used of 216, largest free block 9-27 MB; strip's 30 MB shrub vector failed          |
| The same, trees unpacked 1 MB at a time              | 51 of 53 (3 Vita3K runs), then 50 of 53 (4) on the final tree: 2-4 MB vectors fail with the heap at 150-180 MB                                     |
| Haven City boot on the final Jak 2 VPK               | OK: -43.0 dBFS, 10.2 m walked (machine loaded: two other Vita3K runs), 0 GL errors                                                                 |
| Jak 1 on the final VPK (the loader changes run too)  | `vita:play` OK, 0 GL errors, every phase audible; `vita:suite` 74 of 74, 987 s                                                                     |
| Desktop suites on the final tree (133aadeaf)         | Jak 2 57 of 57 (251135 frames, 621 s); Jak 1 35 of 35 (162023 frames, 378 s)                                                                       |

### Jak 3

Method: `goal2c-mixed.py --game jak3`, `vita-goal2c.py --game jak3`,
`vita-boot.py` and `vita-suite.py` on the M-series Mac mini under heavy load
from other jobs (load average 30 to 38), Vita3K build 4477, state `home-jak3`.

| Check                                                       | Result                                                                                                          |
| ----------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------- |
| Extraction from the ISO                                     | out/jak3: iso 4.4 GB, fr3 869 MB                                                                                |
| goal2c, desktop mixed mode (kernel engine levels pc)        | 1033 objects, 22572 functions, 2 min; library from IR 40 s                                                      |
| goal2c for the Vita                                         | 1034 objects, 22580 functions and 1034 top levels; 2.0M of 2.23M GPRs narrowed                                  |
| `--twice` (goalc's code twice), before the fixes            | wasall-start: equal after the overlord fixes; ctysluma-start: state differs from 936 (vehicles)                 |
| `--twice` after zeroing what C++ and mips2c leave           | ctysluma-start: 4230 frames equal, state and DMA                                                                |
| Desktop suite, first run (overlord fixes only)              | 1 of the first 13 checks passed (stopped)                                                                       |
| Desktop suite, all fixes (`--suite`, 95 checks)             | 24 pass, 405641 frames, 1870 s; of 71 failures, 52 with the game state equal in every frame (DMA: sprites)      |
| Jak 1 and 2 desktop suites after the Jak 3 work             | Jak 2 57 of 57 (255990 frames, 412 s); Jak 1 35 of 35 (164135 frames, 286 s)                                    |
| Vita VPK (`Release-vita-jak3`)                              | 20.1 MB (Jak 2's 16.7 MB, Jak 1's 12.3 MB)                                                                      |
| Boot in Vita3K, no display                                  | title in 9 to 12 s; `--place wasall-start` in the desert at 17 s                                                |
| Heap with the display, before the batch and hfrag fixes     | renderer created: 139 MB of the heap; desert levels: 203 of 213 MB, then `std::bad_alloc`                       |
| The same after                                              | desert levels: 146 of 176 MB, largest free block 39 MB                                                          |
| `vita:boot --game jak3 --place wasall-start --audio --walk` | passes: -45.4 dBFS, 19.26 m walked, 0 GL errors                                                                 |
| `vita:boot --game jak3 --place ctygenb-start --audio`       | passes: -38.6 dBFS                                                                                              |
| `vita:suite --game jak3`, no display, unpaced               | ctygenb-start's levels never finished loading; the places after it failed                                       |
| The same at 60 frames a second, 150 s per place             | 89 of 91 in 1577 s, one Vita3K session; bikearena isn't on the disc, desrally isn't physical (both fixed since) |
| The same on the final suite (90 places)                     | 90 of 90 in 1281 s, one Vita3K session                                                                          |
| Jak 1 and 2 `vita:suite` on the rebuilt VPKs                | Jak 2 53 of 53 (767 s); Jak 1 74 of 74 (980 s)                                                                  |
| Session 2: mips2c register contexts zeroed                  | desktop suite 92 of 94 (404379 frames, 1596 s); left: ctygenb-start, gungame-start (game state only)            |
| After the flitter and fingerprint fixes                     | desktop suite 94 of 94 (405568 frames, 1271 s)                                                                  |
| Jak 1 and 2 desktop suites after session 2                  | Jak 2 57 of 57 (253452 frames, 329 s); Jak 1 35 of 35 (164744 frames, 194 s)                                    |
| `vita-play-jak3.py` before the glow fix                     | the title's intro scenes: 86403 invalid reads in 5 minutes (`GlowRenderer::draw_sprites`)                       |
| `vita-play-jak3.py` (New Game to the arena, save, load)     | OK: arena at 185 s, 5.5 m walked, 3.48 m jump, saved; loaded in 64 s; 0 GL errors, 0 invalid accesses           |
| Its sound                                                   | title -40.4, menu -56.7, intro -29.4, arena -31.5 dBFS                                                          |
| Heap in the arena with the display                          | 145 to 152 MB of 182 to 185 MB used, largest free block 30 to 33 MB                                             |
| `vita:boot --game jak3 --place wasall-start --audio --walk` | on session 2's VPK: -45.4 dBFS, 19.26 m walked, 0 GL errors, every shader compiled                              |
| `vita:suite --game jak3`, session 2                         | 89 of 90 in 1415 s: templea-start reset to nsta-cave by nstb's failed task                                      |
| The same with the failed task's resetter stopped            | 90 of 90 in 1295 s, one Vita3K session                                                                          |

### Jak 3 with the display, unpaced, progress jumps (Vita3K)

Method: `vita-suite.py --game jak3 [--display] [--tasks] [--headless-fps 0]`,
`vita-walk.py --game jak3 --frame 1600` on the Mac mini under load from other
agents (load average 20 to 28), Vita3K build 4477, states `home-jak3-*` (clones
of `home-jak3` with `vita:data --game jak3`). Heap numbers are the display's
memory lines (newlib used/arena, largest free block).

| Check                                                   | Result                                                                                                                                                               |
| ------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `--display`, M4's VPK                                   | 72 of 90 in 1987 s, 18 sessions: bad_alloc or vitaGL "gave up" at towera/b, comb, rail, minec, desert b/c/g, nstb, precurd                                           |
| Level heap peak there                                   | 38 of 60 MB, nothing fell back                                                                                                                                       |
| Rail levels' GPU data                                   | raila 18 MB static buffers; railb's tie tree 45.2 MB, railc's 29.9 MB; railb-start alone held 94 MB of static buffers, 51 MB in newlib                               |
| Free physically contiguous memory                       | 26 MB (vitaGL had a 2 MB pool)                                                                                                                                       |
| After phycont 24 MB, level heap stages, borrowed lists  | rail places 5 of 6; failures were 7 to 8.5 MB copies of tie index lists in newlib                                                                                    |
| `--display`, all fixes but in-place split and hfrag     | 87 of 90 in 2711 s, 4 sessions: raile (a 7.5 MB tie index list), desert-start (hfrag's 16 MB buffer), nstb (frozen by a failed mission)                              |
| `--display`, 36049ff30's fixes                          | 88 of 90 in 2276 s, 3 sessions: railb2 (5.4 MB `index_temp`), wasall (Vita3K crashed; likely hfrag's 12 MB buffer, below)                                            |
| Its heap                                                | newlib at most 132 of 155 MB used, largest free block down to 2 MB; level heap peak 58 of 60; 0 OpenGL errors                                                        |
| Typical place's heap, before and after                  | city levels 85 to 99 MB used with 39 to 48 MB free in one block (before: 105 to 120, 0 to 30)                                                                        |
| Rail sequence alone (combn, railb to raile)             | 7 of 7 in one session (260 s), level heap peak 41                                                                                                                    |
| Unpaced without the display, before the vblank fix      | ctysluma-start: a level stayed loading; the ISO queue picked the music (`city1`, no read rate yet) every time over the DGO and bank                                  |
| The same after                                          | ctygenb, ctysluma, ctyslumb pass unpaced                                                                                                                             |
| `--tasks`, unpaced                                      | the first 44 of 61 pass (about 10 s each); then the desert beast battle's turret code was called after its level left, and the rest stayed loading                   |
| `GOAL2C_PROGRESS=11` on the desktop                     | `(play-task 11 'debug 'play)` gives `wasstada-fight`, then the jump loads wasall                                                                                     |
| Jak 1 and 2 `vita:suite` (no display) on this runtime   | Jak 1 74 of 74 (505 s); Jak 2 53 of 53 (607 s), one session each                                                                                                     |
| Tie vertices at 24 bytes (16-bit s and t, 8-bit normal) | 88 of 90 in 1766 s, 3 sessions: railb2 (newlib's largest block 0 MB with railb, railc and railb2 in), templex (newlib down to 2 MB after the desert)                 |
| Tie vertices at 20 bytes                                | railb's tree 33.9 MB at 24 bytes, 28.2 at 20; the run failed at pre-intro-start: hfrag's 16 MB vector found no block                                                 |
| Probing vitaGL's pools (renderer created)               | its main memory pool could give 24 MB of 72; 13 MB of it were TFragment's debug buffers (336 KB in each of about 40), 34 MB after the fix                            |
| Per-frame churn                                         | the particles' 3.2 MB storage made new each frame (vitaGL keeps 4 frames): 0.5 MB a frame after; the frame data ring peaked at 8.3 of 5 MB at railb                  |
| railb2 loaded behind railb (`vita:frame`, fresh)        | newlib 111 of 134 MB used, largest block 21 MB (32-byte ties) to 92 of 115, largest 40 (all fixes)                                                                   |
| All fixes but hfrag's GPU pieces                        | 68 of 69 when stopped: wasall-start failed (the desert's 12 MB hfrag vertex buffer found no block; vitaGL's copy into it made Vita3K crash)                          |
| `--display`, all fixes (HEAD)                           | **90 of 90 in 1690 s, one session**, 0 OpenGL errors, no allocation vitaGL gave up on                                                                                |
| Its heap                                                | newlib at most 113 MB used (arena up to 141), largest free block at least 14 MB; level heap peak 59 of 60 (21 allocations, 51 MB, went to newlib); ring peak 11.2 MB |
| Jak 2 `--display` on this runtime                       | 53 of 53 in 796 s, one session; newlib at most 88 MB used (arena 100), largest free block at least 55 MB; level heap peak 50                                         |
| Jak 1 `vita:suite` (no display) on this runtime         | 74 of 74 in 342 s, one session                                                                                                                                       |

### Jak 3's levels drawn (Vita3K, `vita:walk --game jak3`)

Frame 1600 of each place (600 frames after the jump), the Vita's against
render-replay's drawing of the desktop's capture. "Renderers alone" draws the
Vita's own capture on the desktop. Sheet: `out/vita/walk-jak3/sheet.png`
(desktop left, Vita3K right; not in the repository).

| Place            | Result    |   Mean |  PSNR | Renderers alone | Note                                         |
| ---------------- | --------- | -----: | ----: | --------------: | -------------------------------------------- |
| `wasall-start`   | ok        |  5.968 | 25.43 |           25.32 | the sky's clouds streak; hfrag terrain right |
| `wascitya-start` | ok        |  19.82 | 16.13 |           16.28 | the sun's glow through the walls             |
| `wasstada-start` | ok        |  3.165 | 27.37 |           30.02 |                                              |
| `wasintro-start` | ok        |  0.658 | 29.38 |           63.62 |                                              |
| `ctysluma-start` | ok        |  2.856 | 28.23 |           29.02 |                                              |
| `ctyport-start`  | ok        |  7.023 | 23.90 |           25.12 |                                              |
| `ctyinda-start`  | ok        |  3.018 | 25.79 |           34.00 |                                              |
| `stadium-start`  | ok        |  1.339 | 34.10 |           42.85 |                                              |
| `towera-start`   | ok        | 16.134 | 18.12 |           31.00 | the game's frame differs                     |
| `sewer-start`    | ok        | 24.748 | 16.81 |           35.78 | the game's frame differs                     |
| `foresta-start`  | ok        |  2.144 | 32.12 |           34.08 |                                              |
| `templex-start`  | ok        |  6.239 | 26.91 |           31.09 |                                              |
| `minea-start`    | ok        |  12.55 | 20.20 |           39.64 | the game's frame differs                     |
| `nsta-start`     | ok        | 10.926 | 20.11 |           39.33 | the game's frame differs                     |
| `factoryb-start` | ok        | 34.493 | 15.00 |           20.94 |                                              |
| `railb-start`    | not drawn |      - |     - |               - | bad_alloc before frame 1600                  |
| `comba-start`    | ok        |    9.8 | 21.48 |           22.27 | 66 draws Vita3K skipped (vertex ring full)   |
| `precura-start`  | ok        |  5.512 | 28.59 |           30.17 |                                              |

### Jak 2 over every level, from New Game, and every level drawn (Vita3K)

On `vita/jak2`, Vita3K build 4477, the Mac mini loaded by other agents' runs
(load average about 20, three or four Vita3K instances at once).

| Check                                                                | Result                                                                                                                                                                                                                                                                                                              |
| -------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| newlib's heap at 5 s, before the EE starts                           | 98 MB before; 78 MB with the compact tries (20 MB of font bank nodes); 69 MB with the profiler's ring at 256 events (9.5 MB)                                                                                                                                                                                        |
| `vita:suite --game jak2 --display`, level heap 80                    | 50 of 53, 3 sessions: newlib (136 MB) ran out of a 2 MB piece at 111 MB used                                                                                                                                                                                                                                        |
| The same, level heap 48 (newlib 168)                                 | 52 of 53, 2 sessions: `Shrub::set_up_vita_chunks` (render thread) found no 2 MB piece at `dig3-start`                                                                                                                                                                                                               |
| The same, level heap 60 + the renderer's draws                       | 53 of 53 in one session, 775 s: newlib used at most 116 MB, arena at most 153 of 156, level heap peak 49 of 60, 0 OpenGL errors                                                                                                                                                                                     |
| The same with the profiler's 9.5 MB back (final)                     | 53 of 53 in one session, 792 s: newlib used at most 111 MB, arena at most 145 of 156, largest free block at a load at least 10 MB, level heap peak 49 of 60, 0 OpenGL errors                                                                                                                                        |
| `vita:play --game jak2` (final)                                      | OK: prison 375 s after boot, saved at 393 s, restored into the prison 72 s after the second boot, 0 OpenGL errors, 0 invalid accesses                                                                                                                                                                               |
| `vita:play --game jak2`, again from a fresh state (session 2)        | OK: prison 363 s after boot, saved at 377 s, restored 68 s into the second boot, 0 OpenGL errors, 0 invalid accesses before the shutdown (0 after)                                                                                                                                                                  |
| `vita:suite --game jak2 --display`, fresh state (session 2)          | 52 of 53 in 804 s: Vita3K's first session died 10 s after boot, before any place (MoltenVK lost its Vulkan device: `vk::Queue::submit: ErrorDeviceLost`), charged to `game-start`; the second session passed the other 52 places, newlib used at most 107 MB (arena 142), level heap peak 49 of 60, 0 OpenGL errors |
| `vita:suite --game jak2 --display`, fresh state (session 3)          | 53 of 53 in one session, 756 s (the VPK of session 2): newlib used at most 117 MB, arena at most 152 of 156, 0 OpenGL errors, 0 invalid accesses                                                                                                                                                                    |
| The same with the skull gem fix, fresh state and Vita3K shader cache | 53 of 53 in one session, 764 s: newlib used at most 109 MB, arena at most 147 of 156, 0 OpenGL errors, 0 invalid accesses (none after the shutdown either)                                                                                                                                                          |
| `vita:play --game jak2` with the skull gem fix, fresh state          | OK: prison 370 s after boot, saved at 381 s, restored 67 s into the second boot, 0 OpenGL errors and 0 invalid accesses in both boots, title -30.5 dBFS, menu -42, intro -31, prison -46                                                                                                                            |
| `desktop:goal2c-suite --game jak2` (jump kills the title's scene)    | 57 of 57, 251328 frames, 686 s; again with the music fade change: 57 of 57, 251418 frames, 534 s                                                                                                                                                                                                                    |
| Jak 1 on the same tree                                               | `vita:suite` 74 of 74 in 992 s; `vita:play --give-cells` OK (Sandover in 525 s, save restored in 53 s, 0 OpenGL errors, every phase audible)                                                                                                                                                                        |
| goalc-test (CI's filter)                                             | 1749 of 1749                                                                                                                                                                                                                                                                                                        |

`vita:play --game jak2` (`vita-play-jak2.py`): the title's menu, New Game, the
first file (the game writes the save there), the intro's four scenes (Samos'
hut, the rift, Haven City's square, the prison; levels village1, introcst,
ctyindb, introcst, prison) in about 5 minutes, the save icon's notice closed,
then in the prison the left stick (6.1 m walked) and x (a 3.5 m jump), a save
through `auto-save-user`, and on a second boot Load Game and the first file (its
thumbnail shows) back into the prison. Phases' sound: title -31 dBFS, menu -43,
intro -31, prison -46. 0 OpenGL errors in both boots. Of four runs, the first
two lost a menu press (the script now waits for the menu to take input) and one
had 5 invalid reads in Vita3K: the command channel's own `get` of a `ppointer`
(fixed). A verifier's clean run failed on 1 invalid read 0.1 s after "Shutting
down game": the EE worker's sleep loop still runs while Vita3K, stopped by the
script's SIGTERM, unmaps the game's memory. The check now counts invalid
accesses until the shutdown and reports the ones after it. Run again from a
fresh state: OK, prison 363 s after boot, saved at 377 s, restored 68 s into the
second boot, 0 OpenGL errors, 0 invalid accesses (0 after the shutdown), title
-30 dBFS, menu -41, intro -31, prison -47.

`vita:walk --game jak2`: frame 1600 at each level's first suite place (the jump
600 frames after Jak appears, deterministic on both sides), 52 places, all
drawn, 0 OpenGL errors, 0 draws Vita3K skipped (5 places hung in deterministic
mode after "Unload music" until the music fade fix and were drawn again).
"Renderers alone" compares the Vita's frame with its own capture drawn by
`render-replay` on the desktop (the renderer's number: median 32.5 dB, 21.7 to
43.7); "Game's frame" compares that capture's drawing with the desktop game's
frame (whether the Vita's game code built the same frame: the city's levels,
with their traffic and crowds, don't). The sheet, desktop left and Vita right,
is `out/vita/walk-jak2/sheet.png`.

| Place            | Mean |     PSNR |  > 32 | Renderers alone | Game's frame | Vita3K |
| ---------------- | ---: | -------: | ----: | --------------: | -----------: | -----: |
| `prison-start`   |  5.9 | 24.93 dB |  8.8% |        25.99 dB |     33.75 dB |   73 s |
| `vinroom-start`  | 13.3 | 20.31 dB | 22.7% |        21.87 dB |      27.7 dB |   47 s |
| `sewer-start`    | 21.5 | 18.09 dB | 29.2% |        22.72 dB |     19.86 dB |   73 s |
| `sewesc-start`   |  4.8 | 25.44 dB |  4.8% |        25.99 dB |      35.3 dB |   70 s |
| `tomb-start`     |  4.5 | 26.94 dB |  3.7% |        34.93 dB |     27.61 dB |   66 s |
| `tombd-start`    |  1.9 | 33.28 dB |  1.8% |        33.62 dB |     43.99 dB |   60 s |
| `tombboss-start` |  1.2 | 36.44 dB |  0.3% |        40.01 dB |     38.67 dB |   64 s |
| `under-start`    |  7.6 | 26.83 dB |  4.8% |         34.6 dB |     27.62 dB |   60 s |
| `palcab-start`   |  4.2 | 21.97 dB |  3.2% |         37.1 dB |      22.0 dB |   76 s |
| `palent-start`   |  2.3 | 33.74 dB |  0.4% |        38.56 dB |     35.06 dB |   87 s |
| `forexita-start` |  1.1 | 38.14 dB |  0.2% |        42.46 dB |      39.9 dB |   91 s |
| `forresca-start` |  2.1 | 32.22 dB |  1.8% |        32.85 dB |     40.75 dB |   70 s |
| `fordumpa-start` |  1.7 | 34.01 dB |  0.8% |        37.25 dB |     36.29 dB |   61 s |
| `fordumpc-start` |  8.1 | 25.37 dB |  6.9% |        29.75 dB |     28.17 dB |   62 s |
| `strip-start`    |  2.0 | 30.78 dB |  1.9% |        37.11 dB |      31.8 dB |   86 s |
| `ruins-start`    |  1.7 | 32.96 dB |  1.5% |        33.47 dB |     42.26 dB |  132 s |
| `atoll-start`    |  4.9 | 29.95 dB |  0.8% |        30.51 dB |     38.87 dB |  154 s |
| `mountain-start` |  5.1 |  27.2 dB |  3.9% |        31.21 dB |     28.92 dB |   86 s |
| `forest-start`   |  3.1 | 32.07 dB |  1.2% |         34.3 dB |     35.32 dB |  140 s |
| `mincan-start`   |  1.0 | 38.17 dB |  0.3% |        43.65 dB |     39.35 dB |   60 s |
| `ctygena-start`  |  9.6 | 19.04 dB | 10.9% |        24.67 dB |     20.36 dB |   58 s |
| `ctygenb-start`  | 10.1 | 19.69 dB | 14.0% |        24.03 dB |     21.31 dB |   56 s |
| `ctygenc-start`  |  7.7 |  19.8 dB |  6.6% |        21.74 dB |     23.77 dB |   58 s |
| `ctysluma-start` |  9.1 | 19.96 dB | 10.1% |        30.58 dB |     20.35 dB |   55 s |
| `ctyslumb-start` |  8.8 | 19.51 dB |  9.8% |        32.52 dB |     19.71 dB |   56 s |
| `ctyslumc-start` |  5.6 | 22.48 dB |  5.3% |        33.67 dB |     22.79 dB |   54 s |
| `ctyport-start`  |  6.4 | 22.01 dB |  6.8% |        33.97 dB |     22.25 dB |  122 s |
| `ctyfarma-start` |  3.4 | 29.44 dB |  3.5% |        39.04 dB |     29.86 dB |   81 s |
| `ctyfarmb-start` |  6.4 | 21.79 dB |  5.1% |        29.66 dB |     22.56 dB |   97 s |
| `ctyinda-start`  |  4.0 | 25.08 dB |  5.9% |        39.95 dB |     25.22 dB |   67 s |
| `ctyindb-start`  |  3.8 | 22.24 dB |  3.7% |        43.68 dB |      22.3 dB |   72 s |
| `consite-start`  |  4.3 | 29.23 dB |  2.0% |        37.35 dB |     29.08 dB |   71 s |
| `stadium-start`  |  3.7 | 24.67 dB |  4.8% |        29.84 dB |     26.26 dB |  100 s |
| `stadiumb-start` |  2.8 | 28.72 dB |  1.8% |        29.99 dB |     34.56 dB |  110 s |
| `stadiumc-start` |  6.2 | 25.21 dB |  6.0% |        25.78 dB |     35.01 dB |   95 s |
| `stadiumd-start` |  1.9 | 34.19 dB |  0.8% |         36.8 dB |      37.1 dB |   77 s |
| `skatea-start`   |  3.9 | 28.67 dB |  2.3% |        34.44 dB |     29.51 dB |   62 s |
| `onintent-start` |  3.6 | 24.76 dB |  3.5% |        29.25 dB |     26.71 dB |   78 s |
| `kiosk-start`    |  6.8 | 22.62 dB |  7.0% |        25.33 dB |     26.34 dB |   64 s |
| `oracle-start`   |  6.2 | 22.47 dB |  8.0% |        23.24 dB |     27.32 dB |   44 s |
| `hideout-start`  |  3.2 | 27.53 dB |  3.1% |        28.69 dB |     33.94 dB |   47 s |
| `hiphog-start`   |  3.2 |  26.5 dB |  2.7% |         29.1 dB |     29.92 dB |   53 s |
| `gungame-start`  |  1.3 |  35.0 dB |  0.4% |        39.38 dB |     36.46 dB |   49 s |
| `dig1-start`     | 24.5 | 17.17 dB | 39.8% |        32.12 dB |     17.39 dB |   74 s |
| `dig3-start`     |  2.8 | 29.18 dB |  1.5% |        29.57 dB |     39.86 dB |   58 s |
| `caspad-start`   |  4.8 | 22.34 dB |  9.0% |        22.82 dB |     39.25 dB |   75 s |
| `castle-start`   |  1.4 | 36.32 dB |  0.3% |        40.06 dB |     38.35 dB |   61 s |
| `casboss-start`  |  4.3 |  25.1 dB |  4.6% |        25.41 dB |     36.45 dB |   76 s |
| `village1-start` |  4.4 | 29.49 dB |  2.7% |        30.57 dB |     35.85 dB |   99 s |
| `nest-start`     |  1.1 | 39.96 dB |  0.1% |        42.54 dB |     43.37 dB |   75 s |
| `nestb-start`    |  7.5 | 27.04 dB |  3.0% |        41.64 dB |     27.14 dB |   68 s |
| `title-start`    | 93.7 |  6.75 dB | 90.1% |        26.35 dB |      6.66 dB |   62 s |

What the low ones show (desktop, the Vita's capture on the desktop, the Vita):

- Glows (sprite glow: lamps, the eco vents, the guards' red lights) all show on
  the Vita, through walls and in front of Jak, because their occlusion probes
  need the scene's depth as a texture and the Vita has none (README, Jak 2).
  This is most of the difference at `vinroom`, `caspad`, `kiosk`, `casboss`, the
  city's levels at night (`ctygen*`: rows of street lamps) and `prison`.
- `oracle-start`: a green eco disc on the left was black on the Vita. Vita3K
  translates a shader once, for the formats of the textures its first draw
  samples, and keys that translation by the program alone. The texture
  animator's shader first sampled the sky's one-channel noise textures, so every
  texture it sampled after them gave only red, and the skull gem's layers had no
  alpha. The noise textures are now four channels in a byte on the Vita
  (`GL_INTENSITY`, sce_gxm's U8_RRRR); the disc is green (frame 1600: renderers
  alone 24.29 dB, was 23.24; the game's frame differs more from the desktop's in
  this run, 24.12 dB, so the row above is the old run's). A Vita3K state that
  ran an older VPK keeps the old translation in `cache/shaders/OGVT00020` until
  that folder is removed. On a Vita, sce_gxm takes the format from the texture,
  so this was likely Vita3K only.
- `mountain-start`: the sky's clouds streak (Next).
- `title-start`: the desktop game draws the title's demo screen as a
  checkerboard at frame 1600, the Vita its intro scene (the game's frames
  differ; the renderers alone are 26.4 dB).
- `sewer-start`: the same glows, and the game's frame differs (an enemy's pose).

### Jak 2's renderers on vitaGL (replay app, Vita3K)

`vita:replay --game jak2 --capture out/vita/frame/jak2/<place>-1600/vita.fcap --only <renderer>`:
the Vita runtime's own capture of the walk's frame, drawn with one renderer by
the replay app (vitaGL, Vita3K build 4477) and by `render-replay` on the
desktop, with the levels the frame needs. What each renderer draws there, and
the two drawings compared:

| Place            | Renderers                                                               | Levels            |     PSNR | Mean |
| ---------------- | ----------------------------------------------------------------------- | ----------------- | -------: | ---: |
| `hideout-start`  | `sprite` (particles and sprite glow)                                    | ctysluma, hideout | 56.32 dB | 0.12 |
| `prison-start`   | `sprite`                                                                | prison            | 36.93 dB | 0.53 |
| `vinroom-start`  | `sprite` (the room's holograms and lights)                              | vinroom           | 31.11 dB | 2.60 |
| `prison-start`   | `merc` (Jak, his eyes from the eye renderer, the guards)                | prison            | 33.86 dB | 1.11 |
| `oracle-start`   | `gmerc-lcom-tfrag` (the disc: the texture animator's skull gem texture) | oracle            | 35.87 dB | 0.30 |
| `mountain-start` | `sky-draw` (the sky: its clouds streak on the Vita, Next)               | mountain          | 29.61 dB | 3.01 |

Texture uploads and the texture animator run in every one (`--only` keeps them).
The replay app drew the oracle's disc green while the game runtime drew it
black: in the runtime, the texture animator's shader had first sampled a
one-channel texture, which Vita3K's translation of it kept (above; fixed). Not
covered by a capture: Shadow2 and Warp draw nothing in any of the 52 walk frames
(the desktop's drawing of each frame's capture with tfrag, tie, shrub and merc
is the same with and without them), and ProgressRenderer draws the menus, which
the walk's frames don't show; the play check's screenshots show the title menu,
the file menus and the save notice on the Vita. Jak 2 has no hfrag or depth-cue
renderer.

### M4 integration (vita/jak2 and vita/cleanup merged)

Method: the checks after merging both branches into `vita/port` (78c53a5b7), on
this Mac (load average 4 to 12 from my own jobs), Vita3K build 4477. Vita builds
are `vita:runtime` defaults (narrowing 1, typed calls with the exact
pointer-argument rules). Each Vita3K run had a fresh state of its own (a clone
of `home-runtime`, Vita3K's shader cache removed); at most two headless suites
ran at once, and each play run ran alone.

| Check                              | Result                                                                                                                                                              |
| ---------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| goalc-test (CI's filter)           | 1750 of 1750 in 63 s                                                                                                                                                |
| `desktop:goal2c-suite` (Jak 1)     | 35 of 35, 162852 frames, 327 s                                                                                                                                      |
| `desktop:goal2c-suite --game jak2` | 57 of 57, 255134 frames, 451 s                                                                                                                                      |
| `desktop:goal2c-suite --game jak3` | 94 of 94, 406229 frames, 1830 s                                                                                                                                     |
| VPKs                               | Jak 1 12,544,510 bytes (808112 of 916088 registers narrowed); Jak 2 17,172,343 (1472108 of 1688408); Jak 3 20,676,926 (1945088 of 2233530)                          |
| `vita:suite` (no display)          | Jak 1 74 of 74 in 384 s; Jak 2 53 of 53 in 306 s; Jak 3 90 of 90 in 1275 s; each in one Vita3K session                                                              |
| `vita:play` (Jak 1)                | OK in 216 s: Geyser Rock at 69 s (cells given), Sandover at 153 s, saved at 167 s, restored 45 s into the second boot, 0 OpenGL errors, every phase -28 to -38 dBFS |
| `vita:play --game jak2`            | OK in 457 s: prison at 373 s, 6.1 m walked, 3.48 m jump, saved at 387 s, restored 65 s into the second boot, 0 OpenGL errors, 0 invalid accesses in both boots      |
| `vita:play --game jak3`            | OK in 244 s: arena at 191 s, 5.5 m walked, 3.48 m jump, saved at 205 s, restored 34 s into the second boot, 0 OpenGL errors, 0 invalid accesses in both boots       |
| Jak 3's heap in that run           | newlib at most 116 MB in use, arena 142 of 156, largest free block at least 13 MB; level heap peak 28 of 60, nothing fell back (before the merge: 152 of 185 used)  |
| Android (`android:native`)         | arm64 full; x86_64 every C and C++ file, stops at the NDK's yasm (no Rosetta)                                                                                       |

Sound in the play runs: Jak 1 title -28.6 dBFS, menu -38.4, intro -32.2, Geyser
Rock -32.5, the warp -32.2, Sandover -33.7; Jak 2 title -30.4, menu -43.3, intro
-31.3, prison -46.4; Jak 3 title -40.7, menu -51.2, intro -29.4, arena -31.5.
Not run after the merge: `vita:replay-check`, `vita:mechanics`, the suites with
the display, `vita:walk`, and anything on a Vita.

### M3 integration (vita/polish and vita/narrow merged)

Method: the checks after merging both branches into `vita/port`, on this Mac
with other jobs and up to four Vita3K runs at once (Vita3K build 4477). Vita
builds are `vita:runtime` defaults (narrowing 1, typed calls 1) for both games.

| Check                                     | Result                                                                                         |
| ----------------------------------------- | ---------------------------------------------------------------------------------------------- |
| goalc-test (CI's filter)                  | 1749 of 1749                                                                                   |
| `desktop:goal2c-suite` (Jak 1)            | 35 of 35, 161825 frames, 347 s                                                                 |
| `desktop:goal2c-suite --game jak2`        | 57 of 57, 254233 frames, 486 s (56 of 57 before restoring the mixed-mode fixes polish dropped) |
| Jak 1 VPK                                 | 12.2 MB; 834328 of 916088 registers narrowed, 6465 typed entries                               |
| Jak 1 `vita:suite`                        | 74 of 74 in 978 s                                                                              |
| Jak 1 `vita:play`                         | OK: course by pad, Sandover, save loaded after a restart, 0 OpenGL errors, 875 s of sound      |
| Jak 1 `vita:replay-check`                 | training-start, village1-hut: state and DMA equal; finalboss-fight: state equal, DMA 268/4203  |
| Jak 2 VPK                                 | 16.6 MB (17.3 before narrowing); 1517881 of 1688408 narrowed, 10000 typed entries              |
| Jak 2 Haven City (`vita:boot ... --walk`) | OK: -42.2 dBFS, 18.77 m walked, 0 OpenGL errors                                                |
| Jak 2 `vita:suite --game jak2`            | 52 of 53 twice (`game-start`, the title's scene; Next 2), then 53 of 53 (755 s) with the fix   |
| Android (`android:native`)                | arm64 full; x86_64 every C and C++ file, stops at the NDK's yasm (no Rosetta)                  |

### Cleanup (vita/cleanup)

Method: the checks after the cleanup track's changes, on this Mac with other
tracks' builds and Vita3K runs (load average 20 to 40), Vita3K build 4477, the
`vita:runtime` default build (narrowing 1, typed calls `pPf` with the exact
pointer-argument rules, b0fbab02a and after; vita/port merged to 43fa4d227).
Each Vita3K run has its own state folder.

| Check                                    | Result                                                                                                                                                                |
| ---------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| goalc-test (CI's filter)                 | 1750 of 1750, on free DECI2 ports                                                                                                                                     |
| Jak 1 VPK                                | 12.54 MB (12,544,990 bytes); 12.70 with every pointer-like argument 64-bit, 12.22 with every one 32-bit (wrong: handles lost their pids)                              |
| Jak 1 typed convention                   | 5592 typed entries; 3149 pointer-like parameters and 12820 call arguments stay 64-bit                                                                                 |
| `vita:replay-check`, 60 s after the jump | `finalboss-fight` (with the desktop run), `training-start`, `village1-hut`: game state and DMA chain equal in all 4203 frames                                         |
| `GOAL2C_CHECK_WIDE=1` build              | the three replays and `vita:suite` 74/74: no typed call dropped an upper half (before the call-side rule: `add-rider!`, 50+ times at finalboss-fight)                 |
| `vita:play`                              | OK 3 runs of 4, 3.6 to 4 minutes each, the last two in a row; the other died to Vita3K's `VK_ERROR_DEVICE_LOST` (MoltenVK) while a suite and other tracks' Vita3K ran |
| `vita:suite` (no display)                | 74 of 74 in 412 and 390 s in a row; earlier 492, 501, 366 and 428 s (was 978); one run 73: a fake ISO read failed in Vita3K, now read again (9aa9979ff)               |
| `vita:suite` soak per place              | 10 s of game time (600 frames) once the level is active; before, 10 real seconds, thousands of frames without a display                                               |
| Jak 2 with the same default              | VPK 17.17 MB; 7585 typed entries, 4917 parameters and 25438 call arguments 64-bit; `vita:suite --game jak2` (no display) 53 of 53 in 309 s                            |
| `vita:mechanics`                         | flutflut, klaww, dark-eco-plant, gol-and-maia ok, 74 s for all four                                                                                                   |
| newlib's heap at `main`                  | 373 KB (was 32 MB: every game's font tries 22 MB, the profiler's buffer 9.7 MB)                                                                                       |
| newlib's heap at the title, no display   | 8 MB used (was 39)                                                                                                                                                    |

### goal2c in mixed mode (desktop, arm64)

Method: `mise run desktop:goal2c-suite` on an M-series Mac mini shared with
other jobs. The library is built from goal2c's LLVM IR (`<obj>-mixed.ll`). Each
check is two runs of gk without a display, in deterministic mode: goalc's code
(with the library loaded and every object kept in goalc's code, so goalc's
kernel but the native suspend) and mixed mode, with all 512 objects translated
(10025 functions) and the native kernel. A level check jumps to the continue
point 600 frames after `*target*` appears, then follows
`vita/scripts/goal2c-route.txt` (run, jump, punch, spin, crouch). `+progress`
checks close tasks and set power cells first, as jak-vita did for the zoomer,
the flut flut and the final boss; the pad script doesn't get Jak onto the
vehicles, so those levels' code runs but not their vehicle mechanics. `+debug`
checks boot with `-debug`, so the debug segments' functions run too.
`boot+jak-vita-route` plays jak-vita's recorded play from boot. Its sync points
(Jak's position each second, as jak-vita recorded it on x86) stop matching at
frame 2460, 41 s in: Jak's position differs there in the low bits of its floats,
likely goalc's arm64 float code against its x86 code, and he then drifts off the
recorded path. Both runs here still match each other for all 180 s, so the check
is good for determinism, but past 41 s it doesn't play the route that was
recorded; a recording made on this fork would. Each frame's DMA chain (masking
fields the renderer ignores) and game state are hashed; a check passes when
every frame's two hashes match.

| Check                       | Functions translated | Frames compared | Game time compared | Result | Took |
| --------------------------- | -------------------: | --------------: | -----------------: | ------ | ---: |
| `training-start`            |                 4624 |            4579 |             66.3 s | same   | 14 s |
| `village1-hut`              |                 4899 |            4300 |             61.6 s | same   | 14 s |
| `beach-start`               |                 4899 |            4461 |             64.3 s | same   | 14 s |
| `jungle-start`              |                 4808 |            4560 |             66.0 s | same   | 15 s |
| `jungle-tower`              |                 4889 |            4737 |             68.9 s | same   | 12 s |
| `misty-start`               |                 4993 |            4364 |             62.7 s | same   | 13 s |
| `firecanyon-start`          |                 4725 |            4454 |             64.2 s | same   | 11 s |
| `village2-start`            |                 4933 |            4242 |             60.7 s | same   | 17 s |
| `sunken-start`              |                 5161 |            4478 |             64.6 s | same   | 16 s |
| `sunkenb-start`             |                 4953 |            4286 |             61.4 s | same   | 21 s |
| `swamp-start`               |                 5130 |            4507 |             65.1 s | same   | 16 s |
| `rolling-start`             |                 5066 |            4543 |             65.7 s | same   | 13 s |
| `ogre-start`                |                 5082 |            4211 |             60.1 s | same   | 19 s |
| `village3-start`            |                 4960 |            4312 |             61.8 s | same   | 19 s |
| `snow-start`                |                 5123 |            4265 |             61.0 s | same   | 12 s |
| `maincave-start`            |                 4948 |            4371 |             62.8 s | same   | 15 s |
| `darkcave-start`            |                 4874 |            4228 |             60.4 s | same   | 13 s |
| `robocave-start`            |                 4883 |            4333 |             62.2 s | same   | 17 s |
| `lavatube-start`            |                 4886 |            4413 |             63.5 s | same   | 12 s |
| `citadel-start`             |                 5123 |            4543 |             65.7 s | same   | 13 s |
| `finalboss-start`           |                 5192 |            4642 |             67.3 s | same   | 11 s |
| `demo-start`                |                 5213 |            4477 |             64.6 s | same   | 14 s |
| `title-start`               |                 4602 |            4383 |             63.0 s | same   | 14 s |
| `intro-start+still+debug`   |                 6975 |            8083 |            124.7 s | same   | 25 s |
| `misty-bike+zoomer`         |                 4993 |            4339 |             62.3 s | same   | 19 s |
| `misty-bike+progress`       |                 4993 |            4604 |             66.7 s | same   | 14 s |
| `firecanyon-start+progress` |                 4725 |            4413 |             63.5 s | same   | 11 s |
| `lavatube-start+progress`   |                 4886 |            4413 |             63.5 s | same   | 12 s |
| `ogre-race+progress`        |                 5082 |            4265 |             61.0 s | same   | 13 s |
| `snow-flut-flut+progress`   |                 5123 |            4270 |             61.1 s | same   | 13 s |
| `finalboss-fight+progress`  |                 5192 |            4222 |             60.3 s | same   | 12 s |
| `village1-hut+debug`        |                 6524 |            4542 |             65.7 s | same   | 13 s |
| `misty-start+debug`         |                 6964 |            4349 |             62.5 s | same   | 12 s |
| `citadel-start+debug`       |                 7127 |            4422 |             63.7 s | same   | 12 s |
| `boot+jak-vita-route`       |                 5015 |           11037 |            183.9 s | same   | 30 s |

All 31 of 31 checks pass from the LLVM IR with the native kernel: 143366 frames
compared in 237 s (two checks at a time, load average under 5), 4 min 20 s for
the task, translating and building the IR included. No translated function stays
in goalc's code in any check, except debug-segment ones in the checks without
`-debug` (the `+debug` checks have none left). In each check the native kernel
resumes threads about 4400 times a second of game time; at `misty-start`, by
262144 resumes it had started 645 threads, run 265076 `reset-and-call`s, 535
catches and as many throws, 753 state jumps and 310 jumps to
`return-from-thread`. From the C (`--c`), `misty-start` also matches for 20 s
(not the whole suite: the C isn't validated each time any more). The 16-byte
lambda patch was checked by forcing it on every lambda (a temporary build):
`misty-start` matched for 30 s with all 1510 patched lambdas entered that way.
After merging the Vita runtime and renderer into `vita/port`, the suite passes
again: 31 of 31, 143198 frames compared in 233 s. With `--c`, `kernel` and
`engine/math` at `village1-hut` match for 30 s (461 functions, the kernel's
jumps included). With `demo-start`, `title-start`, the opening cutscene
(`intro-start+still+debug`: no pad input, `-debug`, 120 s) and the zoomer driven
(`misty-bike+zoomer`), the suite passes 35 of 35: 163259 frames in 340 s (the
four new rows above are from that run; the others are the 31-check run's).
goalc-test with CI's filter: 1740 of 1740.

Functions translated count the ones loaded: functions in the debug segment
(inspect methods, `defun-debug`) only load with `-debug`, which only the
`+debug` checks use. The game runs about 6 times faster than real time without a
display, mixed mode a bit slower than goalc's code (the trampolines).

How much the check catches: one float multiply changed to an add in `atan0`'s C
shows in the game state at frame 1 and in the DMA chain at frame 4; with
`g2c_qf_mul` swapped for `g2c_qf_add` in matrix.c, frame 1 differs. Flipping all
104 float multiplies in the camera functions that write pp changes neither hash
at `misty-start`: those branches don't run there. Built with goalc's x86 edge
cases (`--sem x86`), engine/math still matched, so the edge cases aren't
exercised.

The strict hash (with the fields the renderer ignores) differed between goalc's
code and mixed mode in hundreds of frames per check (578 of 2512 at
`misty-start` with batch A in C). With `bones.gc` zeroing the blerc weights it
differs in none at `village1-hut` and `misty-start`: the weights were most of
it.

### Narrowing and typed calls (phase 2)

Method: `vita-goal2c.py --narrow N` with `GOAL2C_TYPED_CALLS` 0 or 1 for every
configuration, then `narrow-measure.py` compiles each with clang 23.1.6 for the
Cortex-A9 (Thumb-2, NEON, `-O2`, as the runtime build) and sums `.text` over the
518 objects. Instruction counts are static, from `llvm-objdump`, for the 26
functions of `vita/scripts/narrow-hot.txt` that run every frame in play (process
tree, res-lump lookups, vector and matrix math, trigonometry, joints, bones,
particles, time of day, ground probes), in brackets the instructions that touch
the stack. Built 2026-11-30 on this Mac.

| Configuration                  | Registers narrowed | `.text` bytes | vs 64-bit | Hot instructions (stack) |
| ------------------------------ | ------------------ | ------------- | --------- | ------------------------ |
| 64-bit (before)                | 0 of 916088        | 8656338       | 1.000     | 3724 (377)               |
| narrowed where exact           | 770299             | 8642956       | 0.998     | 3708 (370)               |
| level 2 (structure types)      | 852731             | 8483416       | 0.980     | 3627 (318)               |
| typed calls only               | 0                  | 7879356       | 0.910     | 3119 (271)               |
| **narrowed + typed (default)** | 847777             | 7870576       | 0.909     | 3101 (257)               |
| level 2 + typed                | 858364             | 7846994       | 0.907     | 3095 (257)               |

Narrowing alone barely changes the code: clang already drops the upper halves of
most 64-bit math that only feeds 32-bit stores and addresses within a block. The
calling convention is where the 64-bit registers cost: a GOAL `i64` argument
takes a register pair, so a function's third argument goes on the stack. With
typed calls, 6465 of the 10076 functions have a typed entry, and 39072 call
sites call through a signature check (38632 still use the 64-bit convention:
untyped `object` or integer arguments, or no type at the call). A typed call
costs a load and compare of the callee's code before the call. Runtime VPK:
11.42 MB against 11.84 MB.

Correctness: `desktop:goal2c-suite --narrow 1` passes 35/35 (162452 frames). In
Vita3K with the default build (narrowed + typed): `vita:replay-check` at
training-start, misty-start and village1-hut, 4203 of 4203 frames with the same
game state and DMA chain as the desktop, and `vita:suite` 74/74 (977 s). Level 2
differs from frame 1 at training-start; narrowing alone and typed calls alone
each match there too. Without the typed convention's fixes, the boot crashed:
the 64-bit entry tail-called the typed one and wrote its stack arguments past
the top of the stack (the runtime calls entries with fewer arguments than they
declare), and a `none` return in 32 bits broke the DMA.

The bench (`mise run vita:bench`, 599 calls): the narrowed and typed variants
return the same and leave the same memory as the 64-bit IR after every call, on
the desktop and in Vita3K (memory hash `d65b8e2a244b5393` everywhere). Thumb-2
code of the three files: C 37826 bytes, LLVM 22946, narrowed 22816 (0.99), typed
25776 (1.12): in these leaf-heavy files the typed variant adds a 64-bit entry
and adapters per function, which the whole game's callers more than pay back.
Vita3K's timing (not a Vita's): narrowed 1.00, typed 1.03 of LLVM; the bench
calls every function through its 64-bit entry, which adds a call in the typed
variant.

The runtime's `[perf]` lines in Vita3K, through the same deterministic play
(`vita-perf.py`, village1-hut, 3000 frames, no display): 5.86 ms of game thread
per frame for the 64-bit build, 6.04 for narrowed + typed; with the display
(1800 frames) 6.27 and 9.13 ms, and the render thread 26.6 and 67.8 ms. Vita3K's
times move with this Mac's load (other jobs ran, load average about 20), and the
render thread has no narrowed code, so these say nothing about a Vita.

Hardware: none yet.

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
