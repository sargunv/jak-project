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

--capture FILE skips step 1 and draws a capture made elsewhere (any game: the game runtime's own,
as vita:frame's vita.fcap, or the desktop's): step 2 draws it with all its levels at the Vita's
size (desktop-all.png) and keeps the levels that frame needs, then desktop.png; output in
out/vita/replay/[<game>/]capture-<the file's folder>/ (<game>/ for Jak 2 and on).

    mise run vita:replay --capture out/vita/frame/jak2/oracle-start-1600/vita.fcap --only generic

Output in out/vita/replay/<place>-<frame>/. Needs mise run desktop:build (gk, render-replay),
the game's data in out/<game>, and mise run vita:build. Uses Pillow (mise run adds it).
"""

import argparse
import json
import os
import pathlib
import shutil
import socket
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


def capture(place: str, frame: int, out: pathlib.Path, game: str = "jak1") -> None:
    config = tempfile.mkdtemp(prefix="vita-replay-")
    env = dict(
        os.environ,
        GOAL2C_FINGERPRINT="1",
        GOAL2C_JUMP=place,
        OG_SCREENSHOT_FRAMES=str(frame),
        OG_FRAME_CAPTURE_FRAMES=str(frame),
        OG_SCREENSHOT_DIR=str(out),
        OG_FORCE_WINDOWED="1",  # never fullscreen: someone may be using this machine
    )
    # a free port: other runs of the game may be up at the same time
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    cmd = [str(GK), "--disable-ansi", "--game", game, "--port", str(port)]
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


def render_replay(
    out: pathlib.Path,
    name: str,
    res: tuple[int, int, int],
    levels: list[str] | None = None,
    only: list[str] | None = None,
) -> pathlib.Path:
    png = out / name
    w, h, msaa = res
    cmd = [str(REPLAY), str(out / "capture.fcap"), "-o", str(png), "--proj-path", str(ROOT)]
    cmd += ["--width", str(w), "--height", str(h), "--msaa", str(msaa)]
    if levels:
        cmd += ["--levels", *levels]
    if only:
        cmd += ["--only", *only]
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


def prune_levels(
    out: pathlib.Path, levels: list[str], reference: str = "game.png", res=GAME_RES
) -> list[str]:
    """Drop each level whose absence leaves render-replay's frame identical to the reference (the
    game's screenshot, or the capture drawn with all its levels at res).

    The frame's renderers look up every loaded level, but often draw from fewer, and the Vita
    has the memory for few levels while their textures aren't compressed."""
    kept = list(levels)
    for level in levels:
        trial = [k for k in kept if k != level]
        if not trial:
            continue
        render_replay(out, "prune.png", res, trial)
        if compare(out / reference, out / "prune.png", out / "prune-diff.png")["mean"] == 0:
            kept = trial
    for name in ["prune.png", "prune-diff.png", "prune.log", "prune.shaders.json"]:
        (out / name).unlink(missing_ok=True)
    return kept


def levels_of(out: pathlib.Path, log: str = "desktop-game-res.log") -> list[str]:
    for line in (out / log).read_text().splitlines():
        if "frame replay:" in line and "levels loaded:" in line:
            names = line.split("levels loaded:")[1].split(", memory")[0]
            return [n.strip() for n in names.split(",") if n.strip()]
    raise SystemExit("couldn't find the capture's levels in render-replay's log")


def vita(
    out: pathlib.Path, seconds: int, only: list[str], multidraw: bool, game: str = "jak1"
) -> dict:
    # A Vita3K state folder of its own (vita3k-run.sh's OG_VITA3K_STATE), so other runs at the
    # same time don't touch its memory card
    home = pathlib.Path(os.environ["VITA3K_HOME"])
    # Vita3K builds before 4477 garble draws from large vertex buffers (vita/tools/versions.sh)
    pins = (ROOT / "vita/tools/versions.sh").read_text()
    pinned = next(
        line.split("=")[1] for line in pins.splitlines() if line.startswith("VITA3K_BUILD=")
    )
    stamp = home / ".opengoal-vita-stamp"
    installed = stamp.read_text().strip() if stamp.exists() else "none"
    if installed != pinned:
        print(f"warning: Vita3K {installed} in {home}, {pinned} pinned: run mise run vita:setup")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", home / "home-replay"))
    fs = state / "Library/Application Support/Vita3K/Vita3K/fs"
    ux0 = fs / "ux0"
    # libshacccg.suprx, from a Vita, where vita:run's state has it (docs/vita/README.md)
    shacccg = fs / "ur0/data/libshacccg.suprx"
    default = home / "home/Library/Application Support/Vita3K/Vita3K/fs/ur0/data/libshacccg.suprx"
    if not shacccg.exists() and default.exists():
        shacccg.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(default, shacccg)
    data = ux0 / "data/opengoal"
    (data / "replay").mkdir(parents=True, exist_ok=True)
    (data / f"out/{game}/fr3").mkdir(parents=True, exist_ok=True)
    shutil.copy(out / "capture.fcap", data / "replay/capture.fcap")
    shutil.copy(out / "levels.txt", data / "replay/levels.txt")
    (data / "replay/multidraw").unlink(missing_ok=True)
    if multidraw:
        (data / "replay/multidraw").write_text("")
    only_txt = data / "replay/only.txt"
    only_txt.unlink(missing_ok=True)
    if only:
        only_txt.write_text("".join(f"{name}\n" for name in only))
    for level in ["GAME", *(out / "levels.txt").read_text().split()]:
        shutil.copy(ROOT / f"out/{game}/fr3/{level}.fr3", data / f"out/{game}/fr3/{level}.fr3")
    run_dir = out / "vita3k"
    cmd = ["vita/tools/vita3k-run.sh", str(VPK), "--out", str(run_dir)]
    cmd += ["--timeout", str(seconds), "--log", "ux0:data/opengoal/replay.log"]
    # once the app has drawn the frame a few times; Vita3K compiles pipelines as they're needed
    cmd += ["--screenshot-when", "ux0:data/opengoal/replay.log:ready for the screenshot"]
    cmd += ["--config", "async-pipeline-compilation: false"]
    env = dict(os.environ, OG_VITA3K_STATE=str(state))
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, env=env)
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
    reference = out / (f"desktop-{'-'.join(only)}.png" if only else "desktop.png")
    report["vita_vs_desktop"] = compare(reference, shot, out / "diff-vita.png", resize=True)
    report["compared"] = "yes"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--place", default="training-start")
    parser.add_argument("--frame", type=int, default=1400)
    parser.add_argument("--steps", default="capture,desktop,vita")
    parser.add_argument(
        "--seconds", type=int, default=120, help="how long the app may take to draw in Vita3K"
    )
    parser.add_argument(
        "--multidraw",
        action="store_true",
        help="on the Vita, draw the background as the desktop does (many small draws)",
    )
    parser.add_argument(
        "--only",
        default="",
        help="draw only these kinds of renderers, comma-separated (tfrag,tie,shrub,merc,generic,"
        "sprite,ocean,other, or part of a renderer's name), on both sides",
    )
    parser.add_argument("--game", default="jak1", help="the game of --capture's levels")
    parser.add_argument(
        "--capture",
        type=pathlib.Path,
        help="draw this frame capture (.fcap) instead of capturing --place's frame",
    )
    args = parser.parse_args()
    steps = args.steps.split(",")
    if args.capture:
        capture_file = args.capture.resolve()
        game_dir = "" if args.game == "jak1" else f"{args.game}/"
        # not <place>-<frame>/, which holds the desktop's own capture of that frame (vita:frame)
        out = ROOT / "out/vita/replay" / f"{game_dir}capture-{capture_file.parent.name}"
        out.mkdir(parents=True, exist_ok=True)
        report: dict = {"capture": str(args.capture), "game": args.game}
        steps = [step for step in steps if step != "capture"]
        if capture_file != (out / "capture.fcap").resolve():
            shutil.copy(capture_file, out / "capture.fcap")
    else:
        out = ROOT / "out/vita/replay" / f"{args.place}-{args.frame}"
        out.mkdir(parents=True, exist_ok=True)
        report = {"place": args.place, "frame": args.frame}
    if "capture" in steps:
        capture(args.place, args.frame, out)
    if "desktop" in steps and args.capture:
        render_replay(out, "desktop-all.png", VITA_RES)
        levels = prune_levels(out, levels_of(out, "desktop-all.log"), "desktop-all.png", VITA_RES)
        (out / "levels.txt").write_text("".join(f"{level}\n" for level in levels))
        report["levels"] = levels
        render_replay(out, "desktop.png", VITA_RES, levels)
    elif "desktop" in steps:
        render_replay(out, "desktop-game-res.png", GAME_RES)
        report["replay_vs_game"] = compare(
            out / "game.png", out / "desktop-game-res.png", out / "diff-replay.png"
        )
        levels = prune_levels(out, levels_of(out))
        (out / "levels.txt").write_text("".join(f"{level}\n" for level in levels))
        report["levels"] = levels
        render_replay(out, "desktop.png", VITA_RES, levels)
    only = [name for name in args.only.split(",") if name]
    if only:
        report["only"] = only
        levels = (out / "levels.txt").read_text().split()
        render_replay(out, f"desktop-{'-'.join(only)}.png", VITA_RES, levels, only)
    if "vita" in steps:
        report["vita"] = vita(out, args.seconds, only, args.multidraw, args.game)
    (out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report, indent=2))
    print(f"Output in {out.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
