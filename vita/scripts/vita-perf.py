"""Compare Vita runtime builds by their per-frame CPU time ([perf] lines, game/vita/vita_perf.h).

Each VPK runs the same deterministic play in Vita3K: the jump to --place and the desktop pad
script after it (GOAL2C_FINGERPRINT, GOAL2C_JUMP, GOAL2C_REPLAY, as vita:replay-check), so every
build does the same game work frame for frame. The runtime logs a [perf] line every
OG_VITA_PERF frames; this averages the lines after the jump and prints one row per VPK.

    python3 vita/scripts/vita-perf.py out/a.vpk out/b.vpk [--place village1-hut] [--frames 3000]
        [--display]

--display runs with the renderer (render and swap times too); without it, the game thread
alone. Vita3K's times aren't a Vita's: on hardware, use the same env.txt and replay.txt (README,
"On a Vita") and read the [perf] lines of ux0:data/opengoal/log/jak1.log.
"""

import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
PERF = re.compile(
    r"\[perf\] (\d+) frames, ([\d.]+) s, ([\d.]+) fps \| goal ([\d.]+) ms/frame \(max ([\d.]+)\)"
    r" \| wait ([\d.]+) \| render ([\d.]+) ms/frame \(max ([\d.]+), (\d+) frames\) \| swap"
    r" ([\d.]+) \| audio ([\d.]+) ms"
)
STATE = re.compile(r"\[state\] (\d+) ")
JUMP = re.compile(r"\[jump\] frame (\d+)")


def env_txt(place: str, every: int) -> str:
    env = {
        "GOAL2C_FINGERPRINT": "1",
        "GOAL2C_REPLAY": "ux0:data/opengoal/replay.txt",
        "GOAL2C_FLUSH_DENORMALS": "1",
        "GOAL2C_JUMP": place,
        "OG_VITA_PERF": str(every),
    }
    return "".join(f"{k}={v}\n" for k, v in env.items())


def run(vpk: pathlib.Path, args, out: pathlib.Path) -> str:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))
    data = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    if not (data / "out/jak1/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    shutil.rmtree(data / "user", ignore_errors=True)
    shutil.copy(args.replay, data / "replay.txt")
    (data / "env.txt").write_text(env_txt(args.place, args.every))
    args_txt = data / "args.txt"
    old_args = args_txt.read_text() if args_txt.exists() else None
    if not args.display:
        args_txt.write_text("+ --no-display\n")
    elif args_txt.exists():
        args_txt.unlink()
    copy = out / "opengoal.vpk"
    shutil.copy(vpk, copy)
    cmd = [str(ROOT / "vita/tools/vita3k-run.sh"), str(copy), "--timeout", str(args.timeout)]
    cmd += ["--out", str(out / "vita3k"), "--log", "ux0:data/opengoal/log/jak1.log"]
    live = data / "log/jak1.log"
    try:
        with open(out / "vita3k-run.txt", "w") as run_log:
            proc = subprocess.Popen(
                cmd,
                cwd=ROOT,
                env=dict(os.environ, OG_VITA3K_STATE=str(state)),
                stdout=run_log,
                stderr=subprocess.STDOUT,
            )
            while proc.poll() is None:
                time.sleep(2)
                text = live.read_text(errors="replace") if live.exists() else ""
                jump = JUMP.search(text)
                frames = STATE.findall(text[-4000:]) or re.findall(
                    r"\[fingerprint\] (\d+) ", text[-4000:]
                )
                if jump and frames and int(frames[-1]) >= int(jump.group(1)) + args.frames:
                    break
            if proc.poll() is None:
                subprocess.run(["pkill", "-TERM", "-f", f"Vita3K.*{copy}"])
            proc.wait()
    finally:
        (data / "env.txt").unlink(missing_ok=True)
        if old_args is not None:
            args_txt.write_text(old_args)
        else:
            args_txt.unlink(missing_ok=True)
    log = out / "vita3k/jak1.log"
    return log.read_text(errors="replace") if log.exists() else ""


def summarize(text: str) -> str:
    # the lines after the jump: its log line comes before them
    at = text.find("[jump] frame")
    rows = [tuple(map(float, m.groups())) for m in PERF.finditer(text[at if at >= 0 else 0 :])]
    if not rows:
        return "no [perf] lines after the jump"
    n = sum(r[0] for r in rows)

    def mean(i: int) -> float:
        return sum(r[i] * r[0] for r in rows) / n

    drawn = sum(r[8] for r in rows)
    render = sum(r[6] * r[8] for r in rows) / drawn if drawn else 0.0
    return (
        f"{int(n)} frames: goal {mean(3):.2f} ms/frame (max {max(r[4] for r in rows):.1f}), "
        f"wait {mean(5):.2f}, render {render:.2f} ({int(drawn)} drawn), audio {mean(10):.2f} "
        f"ms/buffer"
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("vpks", nargs="+", help="runtime VPKs (opengoal.vpk builds)")
    ap.add_argument("--place", default="village1-hut", help="continue point to jump to")
    ap.add_argument(
        "--replay",
        default=str(ROOT / "vita/scripts/goal2c-route.txt"),
        help="pad script played after the jump",
    )
    ap.add_argument("--frames", type=int, default=3000, help="game frames after the jump")
    ap.add_argument("--every", type=int, default=300, help="frames per [perf] line")
    ap.add_argument("--display", action="store_true", help="with the renderer")
    ap.add_argument("--timeout", type=int, default=900)
    args = ap.parse_args()
    args.replay = str(pathlib.Path(args.replay).resolve())
    out_root = ROOT / "out/vita/perf"
    out_root.mkdir(parents=True, exist_ok=True)
    results = []
    for vpk in args.vpks:
        out = pathlib.Path(tempfile.mkdtemp(prefix="perf-", dir=out_root))
        text = run(pathlib.Path(vpk).resolve(), args, out)
        line = summarize(text)
        results.append((vpk, line))
        print(f"{vpk}: {line} (logs in {out.relative_to(ROOT)})", flush=True)
    print("\nVita3K's times, not a Vita's:")
    for vpk, line in results:
        print(f"  {pathlib.Path(vpk).name}: {line}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
