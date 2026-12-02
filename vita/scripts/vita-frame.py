"""Draw a frame of Jak 1 in the Vita game runtime and compare it with the desktop's.

    mise run vita:frame --place village1-hut --frame 1400

Both games run deterministically (GOAL2C_FINGERPRINT) and jump to the continue point 600 frames
after Jak appears (GOAL2C_JUMP), so frame N is the same frame on both (vita:replay-check shows the
game state matches frame by frame).

1. desktop: vita/scripts/replay.py's capture of frame N (once per place and frame, in
   out/vita/replay/<place>-<frame>/), drawn by render-replay at the Vita's size (960x544, no MSAA)
   with every level the game had loaded: desktop-all.png, the reference.
2. vita: the runtime in Vita3K with the display (env.txt: the same switches, OG_SCREENSHOT_FRAMES
   and OG_FRAME_CAPTURE_FRAMES), which draws frame N at 960x544 and holds it on the screen
   (OG_VITA_FRAME_HOLD) for a screenshot of Vita3K's window (vita.png), and saves the frame's
   capture (vita.fcap). The run fails on OpenGL errors in its log.
3. compare: vita.png against the desktop's render of the Vita's own capture (desktop-of-vita.png:
   the same frame, so the renderers alone), and against desktop-all.png (mean difference and
   PSNR); desktop-of-vita.png against desktop-all.png tells whether the Vita's game code built
   the same frame. At some places the desktop game with a window stops after "Load music" in
   deterministic mode, so there's no desktop capture; the first comparison still runs.

--game jak2 (or jak3) does the same with Jak 2's runtime (Release-vita-jak2) and its bundle; its
frames are in out/vita/frame/jak2/ and out/vita/replay/jak2/.

Output in out/vita/frame/<place>-<frame>/ and report.json there. Uses the Vita3K state folder of
vita:data and vita:boot ($VITA3K_HOME/home-runtime, or OG_VITA3K_STATE).
"""

import argparse
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
VPK = ROOT / "out/build/Release-vita/game/opengoal.vpk"
# --game: the runtime's build, its args file, and the folder prefix of its frames (Jak 1's frames
# stay where they were)
GAMES = {
    "jak1": ("Release-vita", "args.txt"),
    "jak2": ("Release-vita-jak2", "args-jak2.txt"),
    "jak3": ("Release-vita-jak3", "args-jak3.txt"),
}
GAME_DIR = {"jak1": "", "jak2": "jak2/", "jak3": "jak3/"}
sys.path.insert(0, str(ROOT / "vita/scripts"))
replay = __import__("replay")


def desktop(place: str, frame: int, game: str = "jak1") -> pathlib.Path:
    out = ROOT / "out/vita/replay" / f"{GAME_DIR[game]}{place}-{frame}"
    out.mkdir(parents=True, exist_ok=True)
    if not (out / "capture.fcap").exists():
        replay.capture(place, frame, out, game)
    if not (out / "desktop-all.png").exists():
        replay.render_replay(out, "desktop-all.png", replay.VITA_RES)
    return out


def capture_pmode_alp(fcap: pathlib.Path) -> float | None:
    """The PS2 display's alpha in a frame capture (FrameCapture::serialize: a u64 size, then zstd
    of magic, version, game, u64 frame, dma offset, s7 offset, pmode_alp). The game fades the
    screen with it, to 0 while it waits for a level after a continue (blackout): the runtime then
    shows black whatever the buckets drew, which render-replay doesn't do. None without zstd."""
    try:
        from compression import zstd  # Python 3.14
    except ImportError:
        return None
    data = fcap.read_bytes()
    header = zstd.decompress(data[8:])[:32]
    return struct.unpack("<IIiQIIf", header)[6]


def vita(args, out: pathlib.Path) -> dict:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))
    data = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    if not (data / f"out/{args.game}/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    args_txt = data / GAMES[args.game][1]
    if args_txt.exists() and "--no-display" in args_txt.read_text().split():
        args_txt.unlink()  # with the display
    shots = data / "frame"
    shutil.rmtree(shots, ignore_errors=True)
    env_txt = {
        "GOAL2C_FINGERPRINT": "1",
        "GOAL2C_JUMP": args.place,
        "OG_SCREENSHOT_FRAMES": str(args.frame),
        "OG_FRAME_CAPTURE_FRAMES": str(args.frame),
        "OG_SCREENSHOT_DIR": "ux0:data/opengoal/frame",
        # the frame stays on the screen for Vita3K's screenshot
        "OG_VITA_FRAME_HOLD": "10",
    }
    env_txt.update(kv.split("=", 1) for kv in args.env)
    (data / "env.txt").write_text("".join(f"{k}={v}\n" for k, v in env_txt.items()))
    for f in (data / "cmd/in.txt", data / "cmd/out.txt"):
        f.unlink(missing_ok=True)
    run_dir = out / "vita3k"
    vpk = ROOT / f"out/build/{GAMES[args.game][0]}/game/opengoal.vpk"
    cmd = [str(ROOT / "vita/tools/vita3k-run.sh"), str(vpk), "--out", str(run_dir)]
    cmd += ["--timeout", str(args.timeout)]
    # Vita3K's window once the game shows frame N and holds it (the game's own png, read back
    # with glReadPixels, is black in Vita3K on macOS: without memory mapping, which MoltenVK
    # lacks, Vita3K doesn't copy what the GPU drew back to the Vita's memory)
    shown = f"ux0:data/opengoal/frame/frame-{args.frame:05}.shown"
    cmd += ["--screenshot-when", f"{shown}:shown"]
    cmd += ["--log", f"ux0:data/opengoal/log/{args.game}.log"]
    cmd += ["--log", "ux0:data/opengoal/log/boot.log"]
    for c in args.config:
        cmd += ["--config", c]
    env = dict(os.environ, OG_VITA3K_STATE=str(state))
    marker = shots / f"frame-{args.frame:05}.shown"
    fcap = shots / f"frame-{args.frame:05}.fcap"
    start = time.monotonic()
    with open(out / "vita3k-run.txt", "w") as run_log:
        proc = subprocess.Popen(cmd, env=env, stdout=run_log, stderr=subprocess.STDOUT)
        drawn_at = None
        while proc.poll() is None:
            time.sleep(1)
            if drawn_at is None and marker.exists() and fcap.exists():
                drawn_at = time.monotonic()
            # a moment for the screenshot and the capture to be written in full
            if drawn_at is not None and time.monotonic() - drawn_at > 5:
                proc.terminate()
                break
        proc.wait()
    (data / "env.txt").unlink(missing_ok=True)
    report: dict = {"vita3k_seconds": round(time.monotonic() - start)}
    log_path = run_dir / f"{args.game}.log"
    log = log_path.read_text(errors="replace") if log_path.exists() else ""
    gl_errors = re.findall(r".*\[vita\] OpenGL error.*", log)
    report["opengl_errors"] = len(gl_errors)
    report["opengl_error_lines"] = gl_errors[:5]
    # draws Vita3K skipped because its vertex ring was full (they go missing from the frame)
    emu_log = run_dir / "vita3k.log"
    emu = emu_log.read_text(errors="replace") if emu_log.exists() else ""
    report["vita3k_skipped_draws"] = emu.count("vertex ring is full")
    shot = run_dir / "screenshot.png"
    if not marker.exists() or not shot.exists():
        report["drawn"] = False
        return report
    report["drawn"] = True
    shutil.copy(shot, out / "vita.png")
    if fcap.exists():
        shutil.copy(fcap, out / "vita.fcap")
        alp = capture_pmode_alp(fcap)
        if alp is not None:
            report["pmode_alp"] = alp
            # the game blacked out the screen in this frame (vita.png is black on purpose)
            report["blackout"] = alp == 0
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--game", choices=list(GAMES), default="jak1")
    ap.add_argument("--place", default="training-start")
    ap.add_argument("--frame", type=int, default=1400)
    ap.add_argument("--timeout", type=int, default=400, help="seconds Vita3K may run")
    ap.add_argument(
        "--env", action="append", default=[], help="another NAME=VALUE for the Vita's env.txt"
    )
    ap.add_argument(
        "--config", action="append", default=[], help="a Vita3K setting, 'key: value'"
    )
    ap.add_argument("--steps", default="desktop,vita,compare")
    args = ap.parse_args()
    steps = args.steps.split(",")
    out = ROOT / "out/vita/frame" / f"{GAME_DIR[args.game]}{args.place}-{args.frame}"
    out.mkdir(parents=True, exist_ok=True)
    report: dict = {"place": args.place, "frame": args.frame}
    if "desktop" in steps:
        try:
            ref_dir = desktop(args.place, args.frame, args.game)
            shutil.copy(ref_dir / "desktop-all.png", out / "desktop.png")
            shutil.copy(ref_dir / "capture.fcap", out / "desktop.fcap")
        except SystemExit as e:
            # (the desktop game with a window stops after "Load music" at some places in
            # deterministic mode; the comparison with the Vita's own frame still runs)
            report["desktop"] = str(e)
            (out / "desktop.png").unlink(missing_ok=True)
    if "vita" in steps:
        report["vita"] = vita(args, out)
    if "compare" in steps and (out / "vita.png").exists():
        if (out / "vita.fcap").exists():
            # the Vita's capture of the frame, drawn on the desktop: the same frame, so this
            # compares the renderers alone
            (out / "capture.fcap").unlink(missing_ok=True)
            shutil.copy(out / "vita.fcap", out / "capture.fcap")
            replay.render_replay(out, "desktop-of-vita.png", replay.VITA_RES)
            (out / "capture.fcap").unlink()
            report["vita_vs_desktop_render_of_vita_frame"] = replay.compare(
                out / "desktop-of-vita.png", out / "vita.png", out / "diff-render.png"
            )
        if (out / "desktop.png").exists():
            report["vita_vs_desktop"] = replay.compare(
                out / "desktop.png", out / "vita.png", out / "diff.png"
            )
            if (out / "desktop-of-vita.png").exists():
                # did the Vita's game code build the same frame as the desktop's?
                report["vita_frame_on_desktop_vs_desktop"] = replay.compare(
                    out / "desktop.png", out / "desktop-of-vita.png", out / "diff-frame.png"
                )
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    print(f"Output in {out.relative_to(ROOT)}")
    vita_report = report.get("vita", {})
    ok = vita_report.get("drawn", True) and not vita_report.get("opengl_errors", 0)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
