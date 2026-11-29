"""Capture a frame on the desktop, draw it with the Vita's renderer in Vita3K, and compare.

    mise run vita:replay                       # Geyser Rock, frame 1400
    mise run vita:replay --place beach-start --frame 1500

Steps (--steps picks some):

1. capture: boots Jak 1 on the desktop in deterministic mode (GOAL2C_FINGERPRINT), jumps to the
   continue point, and saves the frame's capture (OG_FRAME_CAPTURE_FRAMES) and screenshot. The
   same frame number gives the same frame on every run.
2. desktop: draws the capture with render-replay at the Vita's resolution (960x544, no MSAA),
   the reference, and checks that render-replay at the game's settings matches the game's own
   screenshot.
3. vita: copies the capture and its levels' fr3 files to Vita3K's memory card, runs replay.vpk
   (OGVT00005) and takes a screenshot of Vita3K's window, then compares it with the reference.
   Without libshacccg.suprx in Vita3K, the app only checks the data and draws nothing, and the
   comparison is skipped.

Output in out/vita/replay/<place>-<frame>/. Needs mise run desktop:build (gk, render-replay),
the game's data in out/jak1, and mise run vita:build. Uses Pillow (mise run adds it).
"""

import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
GK = ROOT / "build/Release/bin/game/gk"
REPLAY = ROOT / "build/Release/bin/game/render-replay"
VPK = ROOT / "out/build/vita/replay.vpk"
GAME_RES = (1280, 720, 4)  # what OG_SCREENSHOT_FRAMES uses in opengl.cpp
VITA_RES = (960, 544, 1)

sys.path.insert(0, str(ROOT / "vita/scripts"))
image_diff = __import__("image-diff")


def capture(place: str, frame: int, out: pathlib.Path) -> None:
    config = tempfile.mkdtemp(prefix="vita-replay-")
    env = dict(
        os.environ,
        GOAL2C_FINGERPRINT="1",
        GOAL2C_JUMP=place,
        OG_SCREENSHOT_FRAMES=str(frame),
        OG_FRAME_CAPTURE_FRAMES=str(frame),
        OG_SCREENSHOT_DIR=str(out),
    )
    cmd = [str(GK), "--disable-ansi", "--game", "jak1", "--port", "8152"]
    cmd += ["--proj-path", str(ROOT), "--config-path", config, "--", "-boot", "-fakeiso"]
    shot = out / f"frame-{frame:05}.png"
    with open(out / "gk.log", "w") as log:
        proc = subprocess.Popen(cmd, env=env, stdout=log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 300
        while not shot.exists() and proc.poll() is None and time.monotonic() < deadline:
            time.sleep(1)
        time.sleep(1)
        proc.kill()
        proc.wait()
    shutil.rmtree(config, ignore_errors=True)
    if not shot.exists():
        raise SystemExit(f"capture: the game didn't reach frame {frame}; see {out / 'gk.log'}")
    os.replace(out / f"frame-{frame:05}.fcap", out / "capture.fcap")
    os.replace(shot, out / "game.png")
    (out / f"frame-{frame:05}.shaders.json").unlink(missing_ok=True)


def render_replay(out: pathlib.Path, name: str, res: tuple[int, int, int]) -> pathlib.Path:
    png = out / name
    w, h, msaa = res
    cmd = [str(REPLAY), str(out / "capture.fcap"), "-o", str(png), "--proj-path", str(ROOT)]
    cmd += ["--width", str(w), "--height", str(h), "--msaa", str(msaa)]
    with open(out / f"{png.stem}.log", "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    return png


def compare(a: pathlib.Path, b: pathlib.Path, diff: pathlib.Path, resize=False) -> dict:
    from PIL import Image

    img_a = Image.open(a).convert("RGB")
    img_b = Image.open(b).convert("RGB")
    if img_a.size != img_b.size and resize:
        img_b = img_b.resize(img_a.size, Image.BILINEAR)
    result, d = image_diff.compare(img_a, img_b)
    d.point(lambda v: min(255, v * 4)).save(diff)
    return result


def levels_of(out: pathlib.Path) -> list[str]:
    for line in (out / "desktop-game-res.log").read_text().splitlines():
        if "frame replay:" in line and "levels loaded:" in line:
            names = line.split("levels loaded:")[1].split(", memory")[0]
            return [n.strip() for n in names.split(",") if n.strip()]
    raise SystemExit("couldn't find the capture's levels in render-replay's log")


def vita(out: pathlib.Path, seconds: int) -> dict:
    home = pathlib.Path(os.environ["VITA3K_HOME"])
    ux0 = home / "home/Library/Application Support/Vita3K/Vita3K/fs/ux0"
    data = ux0 / "data/opengoal"
    (data / "replay").mkdir(parents=True, exist_ok=True)
    (data / "out/jak1/fr3").mkdir(parents=True, exist_ok=True)
    shutil.copy(out / "capture.fcap", data / "replay/capture.fcap")
    for level in ["GAME", *levels_of(out)]:
        shutil.copy(ROOT / f"out/jak1/fr3/{level}.fr3", data / f"out/jak1/fr3/{level}.fr3")
    run_dir = out / "vita3k"
    cmd = ["vita/tools/vita3k-run.sh", str(VPK), "--out", str(run_dir)]
    cmd += ["--timeout", str(seconds + 60), "--log", "ux0:data/opengoal/replay.log"]
    cmd += ["--screenshot-at", str(seconds)]
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    (out / "vita3k-run.txt").write_text(result.stdout + result.stderr)
    log = (run_dir / "replay.log").read_text() if (run_dir / "replay.log").exists() else ""
    report = {"vita3k_exit": result.returncode, "log": log.strip().splitlines()[-3:]}
    if "stopped before drawing" in log:
        report["compared"] = "no: libshacccg.suprx isn't in Vita3K, so nothing was drawn"
        return report
    shot = run_dir / "screenshot.png"
    if not shot.exists():
        report["compared"] = "no: no screenshot"
        return report
    report["vita_vs_desktop"] = compare(
        out / "desktop.png", shot, out / "diff-vita.png", resize=True
    )
    report["compared"] = "yes"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--place", default="training-start")
    parser.add_argument("--frame", type=int, default=1400)
    parser.add_argument("--steps", default="capture,desktop,vita")
    parser.add_argument("--seconds", type=int, default=60, help="when to take Vita3K's screenshot")
    args = parser.parse_args()
    steps = args.steps.split(",")
    out = ROOT / "out/vita/replay" / f"{args.place}-{args.frame}"
    out.mkdir(parents=True, exist_ok=True)

    report: dict = {"place": args.place, "frame": args.frame}
    if "capture" in steps:
        capture(args.place, args.frame, out)
    if "desktop" in steps:
        render_replay(out, "desktop-game-res.png", GAME_RES)
        report["replay_vs_game"] = compare(
            out / "game.png", out / "desktop-game-res.png", out / "diff-replay.png"
        )
        render_replay(out, "desktop.png", VITA_RES)
    if "vita" in steps:
        report["vita"] = vita(out, args.seconds)
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    print(f"Output in {out.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
