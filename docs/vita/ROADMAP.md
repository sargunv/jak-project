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

## Notes

- Vita3K on macOS always uses Vulkan through MoltenVK, and never copies GPU
  output back to the app's memory. Tests that read back frames (glReadPixels)
  see black there.
- vitaGL needs `libshacccg.suprx` from a Vita to compile shaders, in Vita3K too.
  Renderer work in Vita3K needs one, or shaders compiled ahead of time on a
  Vita.
