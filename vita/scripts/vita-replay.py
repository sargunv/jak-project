"""Play a desktop pad script on the Vita runtime in Vita3K, and compare each frame with the desktop.

Both runs are deterministic (GOAL2C_FINGERPRINT: a virtual 1/60 s clock, loads that finish in the
frame they're checked, see game/goal2c/goal2c_jak1.h), jump to the same continue point 600 frames
after Jak appears (GOAL2C_JUMP) and then play the same pad script (GOAL2C_REPLAY). Each frame,
both log a hash of the DMA chain sent to the renderer ([fingerprint]) and of the game state
([state]: the process tree with positions, states and animation, the camera, game-info).

1. The desktop: vita/scripts/goal2c-mixed.py --steps check (goalc's code against mixed mode, the
   goal2c library from desktop:goal2c-suite), whose mixed-mode log is the reference.
2. The Vita: the same switches in env.txt on the runtime's memory card (game/vita/vita_platform.h),
   the script copied beside it, a fresh user folder (settings and saves), and Vita3K run until the
   game has logged the frames to compare.
3. Every frame's two hashes compared, from boot to --seconds after the jump.

The Vita runs its own build of the same LLVM IR, for ARMv7 instead of arm64. Floats there follow
the same IEEE single-precision operations (no fused multiply-adds: the IR has no fast-math flags),
except that ARMv7's NEON always flushes denormals to zero, and Vita3K does so in all float math,
VFP included (docs/vita/ROADMAP.md), and the Cortex-A9 has no fused multiply-add, which clang
uses for a * b + c in the desktop's C++ (the mips2c code: collision, bones). Unchecked, from the
first frame a denormal in *math-camera* reads as -0 on the Vita, and from about 6 s after the
jump Jak's velocity differs in its last bits. So both runs flush denormals
(GOAL2C_FLUSH_DENORMALS: FPCR.FZ on the desktop, FPSCR.FZ on the Vita), the desktop's gk is
built without fused multiply-adds in the mips2c code (OG_NO_FP_CONTRACT, in
out/build/desktop-nofma), and then every frame must match. --plain-floats compares with the
plain desktop build instead, to see the difference; --tolerance N lets N differing state
frames pass, --dma-tolerance N as many DMA chain frames.

    python3 vita/scripts/vita-replay.py [--place training-start] [--replay script] [--seconds 60]
    python3 vita/scripts/vita-replay.py --game jak2 --place ctysluma-start

--game jak2 runs the Jak 2 VPK (Release-vita-jak2) against goal2c-mixed.py --game jak2.

Logs go to out/vita/replay/<place>/.
"""

import argparse
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
VPK = ROOT / "out/build/Release-vita/game/opengoal.vpk"
CHECK = ROOT / "out/goal2c/jak1/check"
GAME = "jak1"
FINGERPRINT = re.compile(r"\[fingerprint\] (\d+) ([0-9a-f]+) strict ([0-9a-f]+)")
STATE = re.compile(r"\[state\] (\d+) ([0-9a-f]+) \((\d+) nodes, (\d+) processes")
JUMP = re.compile(r"\[jump\] frame (\d+)")


def parse(text: str) -> tuple[dict[int, str], dict[int, str], int | None]:
    dma = {int(f): h for f, h, _ in FINGERPRINT.findall(text)}
    state = {int(f): h for f, h, _, _ in STATE.findall(text)}
    jump = JUMP.search(text)
    return dma, state, int(jump.group(1)) if jump else None


def desktop_gk() -> pathlib.Path | None:
    """The desktop's gk for the comparison: built with OG_NO_FP_CONTRACT (no fused multiply-adds
    in the mips2c code, as on the Vita) in a build folder of its own, so the desktop build in
    build/Release stays as it is."""
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        preset = "Release-linux-clang"
    else:
        preset = "Release-macos-arm64-clang"
    build = ROOT / "out/build/desktop-nofma"
    steps = [
        ["cmake", "--preset", preset, "-B", str(build), "-DOG_NO_FP_CONTRACT=ON"],
        ["cmake", "--build", str(build), "--target", "gk", "-j6"],
    ]
    for cmd in steps[0 if not (build / "CMakeCache.txt").exists() else 1 :]:
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout[-3000:] + r.stderr[-3000:])
            print(f"desktop: FAIL building gk in {build.relative_to(ROOT)}")
            return None
    return build / "game/gk"


def desktop(args, tag: str) -> pathlib.Path | None:
    gk = desktop_gk() if not args.plain_floats else None
    if gk is None and not args.plain_floats:
        return None
    cmd = [sys.executable, str(ROOT / "vita/scripts/goal2c-mixed.py"), "--steps", "check"]
    cmd += ["--game", GAME]
    cmd += ["--jump", args.place, "--seconds", str(args.seconds), "--tag", tag]
    cmd += ["--replay", args.replay]
    if not args.plain_floats:
        cmd.append("--flush-denormals")
    env = dict(os.environ, **({"OG_DESKTOP_GK": str(gk)} if gk else {}))
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, env=env)
    for line in r.stdout.splitlines():
        if line.startswith("check:"):
            print(f"desktop: {line[7:]}")
    log = CHECK / f"{tag}-mixed.log"
    if r.returncode != 0 or not log.exists():
        print(r.stdout[-2000:] + r.stderr[-2000:])
        print("desktop: FAIL (the desktop's own check didn't pass)")
        return None
    return log


def vita(args, until: int, out: pathlib.Path) -> str:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))
    data = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    if not (data / f"out/{GAME}/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    shutil.rmtree(data / "user", ignore_errors=True)  # as the desktop's fresh config folder
    for f in (data / "cmd/in.txt", data / "cmd/out.txt"):
        f.unlink(missing_ok=True)
    shutil.copy(args.replay, data / "replay.txt")
    env_txt = {
        "GOAL2C_FINGERPRINT": "1",
        "GOAL2C_STATE": "1",
        "GOAL2C_SCRUB_STACK": "1",
        "GOAL2C_REPLAY": "ux0:data/opengoal/replay.txt",
    }
    if args.place:
        env_txt["GOAL2C_JUMP"] = args.place
    if not args.plain_floats:
        env_txt["GOAL2C_FLUSH_DENORMALS"] = "1"
    env_txt.update(kv.split("=", 1) for kv in args.env)
    (data / "env.txt").write_text("".join(f"{k}={v}\n" for k, v in env_txt.items()))
    # without a display, as the desktop's check runs (its DMA chains are compared)
    (data / ("args.txt" if GAME == "jak1" else f"args-{GAME}.txt")).write_text("+ --no-display\n")
    # a copy of the VPK, so stopping this Vita3K (by its VPK's path) leaves others running
    vpk = out / "opengoal.vpk"
    shutil.copy(args.vpk, vpk)
    cmd = [str(ROOT / "vita/tools/vita3k-run.sh"), str(vpk), "--timeout", str(args.timeout)]
    cmd += ["--out", str(out / "vita3k"), "--log", f"ux0:data/opengoal/log/{GAME}.log"]
    live = data / f"log/{GAME}.log"
    start = time.monotonic()
    try:
        with open(out / "vita3k-run.txt", "w") as run_log:
            proc = subprocess.Popen(
                cmd, cwd=ROOT, env=dict(os.environ, OG_VITA3K_STATE=str(state)),
                stdout=run_log, stderr=subprocess.STDOUT,
            )
            last = -1
            while proc.poll() is None:
                time.sleep(2)
                text = live.read_text(errors="replace") if live.exists() else ""
                frames = STATE.findall(text[-4000:])
                last = int(frames[-1][0]) if frames else last
                if last >= until:
                    break
            if proc.poll() is None:
                proc.terminate()
            proc.wait()
    finally:
        (data / "env.txt").unlink(missing_ok=True)
    took = time.monotonic() - start
    log = out / f"vita3k/{GAME}.log"
    text = log.read_text(errors="replace") if log.exists() else ""
    print(f"vita: Vita3K ran {took:.0f} s, to frame {last}")
    return text


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument(
        "--place",
        default="training-start",
        help="continue point to jump to ('' to play a recording from boot)",
    )
    ap.add_argument(
        "--replay",
        default=str(ROOT / "vita/scripts/goal2c-route.txt"),
        help="pad script played after the jump",
    )
    ap.add_argument("--seconds", type=float, default=60, help="game time compared after the jump")
    ap.add_argument("--timeout", type=float, default=900, help="real seconds for Vita3K")
    ap.add_argument("--vpk", default="", help="default: the game's opengoal.vpk")
    ap.add_argument("--game", choices=["jak1", "jak2"], default="jak1")
    ap.add_argument(
        "--tolerance", type=int, default=0, help="differing state frames that still pass"
    )
    ap.add_argument(
        "--dma-tolerance", type=int, default=0, help="differing DMA chain frames that still pass"
    )
    ap.add_argument(
        "--plain-floats",
        action="store_true",
        help="compare with the plain desktop build, denormals kept (to see the drift)",
    )
    ap.add_argument(
        "--desktop-log", help="a desktop mixed-mode log to compare with, instead of a new run"
    )
    ap.add_argument(
        "--env", action="append", default=[], metavar="KEY=VALUE",
        help="another switch for the Vita run (GOAL2C_STATE_DETAIL=<frame>...)",
    )
    args = ap.parse_args()
    global GAME, CHECK
    GAME = args.game
    CHECK = ROOT / f"out/goal2c/{GAME}/check"
    preset = "Release-vita" if GAME == "jak1" else f"Release-vita-{GAME}"
    args.vpk = args.vpk or str(ROOT / f"out/build/{preset}/game/opengoal.vpk")
    args.replay = str(pathlib.Path(args.replay).resolve())
    name = args.place or "boot-" + pathlib.Path(args.replay).stem
    out = ROOT / "out/vita/replay" / name
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    tag = f"vita-replay-{name}"
    ref_log = pathlib.Path(args.desktop_log) if args.desktop_log else desktop(args, tag)
    if ref_log is None:
        return 1
    d_dma, d_state, d_jump = parse(ref_log.read_text(errors="replace"))
    if not args.place:
        d_jump = 0  # from boot: frames count from the first
    if d_jump is None:
        print("desktop: no jump in its log")
        return 1
    until = d_jump + int(args.seconds * 60)
    v_text = vita(args, until, out)
    v_dma, v_state, v_jump = parse(v_text)
    if not args.place:
        v_jump = 0
    print(f"jump: desktop at frame {d_jump}, Vita at frame {v_jump}")
    frames = [f for f in sorted(d_state) if f <= until]
    compared = [f for f in frames if f in v_state]
    diff_state = [f for f in compared if v_state[f] != d_state[f]]
    diff_dma = [f for f in compared if f in v_dma and f in d_dma and v_dma[f] != d_dma[f]]
    print(
        f"compare: {len(compared)} of {len(frames)} frames to frame {until} "
        f"({args.seconds:.0f} s after the jump) logged by both"
    )
    print(
        f"  game state differs in {len(diff_state)} frames"
        + (f", first {diff_state[0]}" if diff_state else "")
    )
    print(
        f"  DMA chain differs in {len(diff_dma)} frames"
        + (f", first {diff_dma[0]}" if diff_dma else "")
    )
    ok = (
        v_jump == d_jump
        and len(compared) == len(frames)
        and len(diff_state) <= args.tolerance
        and len(diff_dma) <= args.dma_tolerance
    )
    print(f"replay: {'ok' if ok else 'FAIL'}; logs in {out.relative_to(ROOT)}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
