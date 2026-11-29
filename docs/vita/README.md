# PS Vita port

Work toward Jak 1 on the PS Vita, then Jak 2 and Jak 3, kept in this fork next
to the Android port. The plan is
[issue #3](https://github.com/sargunv/jak-project/issues/3): compile GOAL ahead
of time to 32-bit ARM, port the runtime, and draw with vitaGL. Nothing of the
game runs on the Vita yet. What's here so far is the toolchain, the emulator set
up for unattended runs, and the phase 0 spikes.

[ROADMAP.md](ROADMAP.md) lists what's done, what's measured, and what's next.

[jak-vita](https://github.com/Diegoio68/jak-vita) (ISC, like OpenGOAL) is a
community port of Jak 1 to the Vita through C. Its `vita/` app and logging were
the starting point for `vita/`, and the files that reuse its code say so.

## Layout

| Path                            | What                                                           |
| ------------------------------- | -------------------------------------------------------------- |
| `vita/CMakeLists.txt`           | The Vita test apps, a CMake project of their own on VitaSDK    |
| `vita/hello/`                   | Draws a test pattern with vitaGL for 10 seconds (`OGVT00001`)  |
| `vita/spike/`                   | Memory and executable memory probes (`OGVT00002`, `OGVT00003`) |
| `vita/common/`                  | Logging to stdout and `ux0:data/opengoal/<app>.log`            |
| `vita/tools/versions.sh`        | Pinned VitaSDK, library packages and Vita3K, with SHA-256s     |
| `vita/tools/setup-*.sh`         | Install those into `$OG_VITA_HOME` (`mise run vita:setup`)     |
| `vita/tools/vita3k-run.sh`      | Runs a VPK in Vita3K and collects logs and screenshots         |
| `vita/tools/vk-screenshot`      | Vulkan layer that saves Vita3K's frames                        |
| `vita/scripts/desktop-smoke.py` | Boots Jak 1 on desktop without a display and starts play       |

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
- Vita3K build 4348 from `Vita3K/Vita3K-builds`, in `$VITA3K_HOME/Vita3K.app`.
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
x86-64 code) is written for Linux x86-64 only (`__linux__ && __x86_64__`: ELF
assembly, `ucontext`, `dlopen`), so macOS x86-64 wouldn't run it either. Without
Rosetta, Colima's Linux VM runs x86-64 containers through QEMU, which is too
slow to build the project. See [ROADMAP.md](ROADMAP.md) for the options.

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
missing, or a screenshot failed.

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

### Shaders in Vita3K

vitaGL compiles shaders on the device with `libshacccg.suprx`, which isn't part
of the firmware: players extract it from their Vita with
[ShaRKF00D](https://github.com/Rinnegatamante/ShaRKF00D). Without it, vitaGL can
clear but not draw with shaders, so `hello` draws its pattern with scissored
clears. To draw with shaders in Vita3K, copy a `libshacccg.suprx` from a Vita to
`ur0:data/` on Vita3K's memory card.

### On a Vita

Install a VPK with VitaShell, or with
[vitacompanion](https://github.com/devnoname120/vitacompanion) over FTP (port
1337). The apps write their logs to `ux0:data/opengoal/`. The apps are unsafe
homebrew (`vita_create_self ... UNSAFE`), which the spikes need for the kernel
memory calls.
