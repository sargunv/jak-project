"""Boot Jak 1 (or Jak 2) on the Vita runtime in Vita3K, and check how far it got.

Runs out/build/Release-vita/game/opengoal.vpk (mise run vita:runtime) with the data bundle
(mise run vita:data) in Vita3K, with its own state folder ($VITA3K_HOME/home-runtime, so it
doesn't share Vita3K's log and memory card with other Vita3K runs), and reads the game's log
(ux0:data/opengoal/log/jak1.log) back. It passes when the log shows the game reached a level:
by default the title screen's (GAMEPLAY: enter title), or with --place, a continue point started
through the command channel (see game/vita/vita_commands.cpp).

The game draws on the screen unless args.txt (vita:data --args, or --no-display here) says
otherwise. With the display, a screenshot of Vita3K's window is taken --shot-after seconds after
the place was reached (or the title, without --place), as screenshot.png in the output folder, and
the run fails on OpenGL errors in the game's log.

    python3 vita/scripts/vita-boot.py [--timeout 300] [--place training-start] [--no-display]

--game jak2 runs out/build/Release-vita-jak2/game/opengoal.vpk (OGVT00020) with its bundle
(vita:data --game jak2), its args-jak2.txt and log/jak2.log. --place isn't there yet for Jak 2
(the command channel is Jak 1's); --env GOAL2C_FINGERPRINT=1 --env GOAL2C_JUMP=<place> jumps
instead (from deterministic mode, as the desktop checks).
"""

import argparse
import os
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
VPK = ROOT / "out/build/Release-vita/game/opengoal.vpk"
OUT = ROOT / "out/vita/run/OGVT00010"
# --game: the VPK, its output folder, its args file and its log
GAMES = {
    "jak1": ("Release-vita", "OGVT00010", "args.txt"),
    "jak2": ("Release-vita-jak2", "OGVT00020", "args-jak2.txt"),
}


def state_dir() -> pathlib.Path:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    return pathlib.Path(
        os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime"))
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--timeout", type=int, default=300, help="seconds to let it run")
    ap.add_argument("--game", choices=list(GAMES), default="jak1")
    ap.add_argument("--vpk", default="", help="default: the game's opengoal.vpk")
    ap.add_argument(
        "--place", help="then start play at this continue point (command channel)"
    )
    ap.add_argument(
        "--expect",
        default=r"GAMEPLAY: enter title",
        help="regex in jak1.log that means the boot reached the title screen's level",
    )
    ap.add_argument(
        "--no-display",
        action="store_true",
        help="boot without a display (writes args.txt; without it, an args.txt without the display "
        "is removed, any other left as it is)",
    )
    ap.add_argument(
        "--vita3k-config",
        action="append",
        default=[],
        help="a Vita3K config key for vita3k-run.sh, e.g. 'texture-cache: false'",
    )
    ap.add_argument(
        "--settle",
        default=r"NOTICE: loaded village1-vis",
        help="regex in jak1.log to wait for after the title before --place: the title loads "
        "Sandover in the background, and a continue point started during that load waits for it "
        "forever ('' to not wait)",
    )
    ap.add_argument(
        "--env",
        action="append",
        default=[],
        help="NAME=VALUE for the runtime's environment (env.txt), e.g. "
        "OG_FRAME_CAPTURE_FRAMES=1200 OG_SCREENSHOT_DIR=ux0:data/opengoal/capture",
    )
    ap.add_argument(
        "--shot-after",
        type=float,
        default=8,
        help="with the display: seconds to wait at the place before the screenshot",
    )
    ap.add_argument(
        "--wait",
        type=float,
        default=0,
        help="seconds to wait at the title before starting play",
    )
    args = ap.parse_args()
    global OUT
    preset, title, args_name = GAMES[args.game]
    game = args.game
    OUT = ROOT / "out/vita/run" / title
    args.vpk = args.vpk or str(ROOT / f"out/build/{preset}/game/opengoal.vpk")
    if game != "jak1" and args.place:
        sys.exit("error: --place is Jak 1's (command channel); use --env GOAL2C_JUMP=<place>")
    if game != "jak1" and args.settle == ap.get_default("settle"):
        args.settle = ""
    state = state_dir()
    env = dict(os.environ, OG_VITA3K_STATE=str(state))
    ux0 = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0"
    data = ux0 / "data/opengoal"
    if not (data / f"out/{game}/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    vpk = pathlib.Path(args.vpk).resolve()
    for f in (data / "cmd/in.txt", data / "cmd/out.txt", data / "cmd/shot.txt"):
        f.unlink(missing_ok=True)
    args_file = data / args_name
    if args.no_display:
        args_file.write_text("+ --no-display\n")
    elif args_file.exists() and "--no-display" in args_file.read_text().split():
        args_file.unlink()  # with the display (another script's args file said without)
    if args.env:
        (data / "env.txt").write_text("".join(e + "\n" for e in args.env))
    else:
        (data / "env.txt").unlink(missing_ok=True)
    args_txt = args_file.read_text() if args_file.exists() else ""
    display = "--no-display" not in args_txt.split()
    cmd = [
        str(ROOT / "vita/tools/vita3k-run.sh"),
        str(vpk),
        "--timeout",
        str(args.timeout),
    ]
    cmd += ["--out", str(OUT)]
    for c in args.vita3k_config:
        cmd += ["--config", c]
    if display:
        # vita3k-run.sh's screenshot once this script writes the file
        cmd += ["--screenshot-when", "ux0:data/opengoal/cmd/shot.txt:now"]
    cmd += [
        "--log",
        "ux0:data/opengoal/log/boot.log",
        "--log",
        f"ux0:data/opengoal/log/{game}.log",
    ]
    start = time.monotonic()
    OUT.mkdir(parents=True, exist_ok=True)
    # a file, not a pipe: vita3k-run.sh prints the logs, more than a pipe holds
    run_log = os.open(
        OUT.parent / f"{title}-run.txt", os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    )
    proc = subprocess.Popen(
        cmd, env=env, stdout=run_log, stderr=subprocess.STDOUT, text=True
    )
    live = data / f"log/{game}.log"
    booted_at = None
    level = None
    sent = 0.0
    reached_at = None
    shot_asked = False

    def shot_done() -> bool:
        """With the display, ask for the screenshot once the wait is over; True when it's taken."""
        nonlocal shot_asked
        if not display:
            return True
        if time.monotonic() - reached_at < args.shot_after:
            return False
        if not shot_asked:
            (data / "cmd").mkdir(exist_ok=True)
            (data / "cmd/shot.txt").write_text("now\n")
            shot_asked = True
            asked[0] = time.monotonic()
            return False
        # the layer saves it within a frame or two; give Vita3K a few seconds
        return time.monotonic() - asked[0] > 4

    asked = [0.0]
    while proc.poll() is None:
        time.sleep(1)
        text = live.read_text(errors="replace") if live.exists() else ""
        if reached_at is not None:
            if shot_done():
                break
            continue
        if booted_at is None and re.search(args.expect, text):
            booted_at = time.monotonic() - start
            print(f"{booted_at:.0f} s: {args.expect}")
            if not args.place:
                reached_at = time.monotonic()
                continue
        if booted_at is not None and args.place and not sent:
            if args.settle and not re.search(args.settle, text):
                continue
            waited = args.settle or "title"
            print(f"{time.monotonic() - start:.0f} s: {waited}, starting {args.place}")
            (data / "cmd").mkdir(exist_ok=True)
            time.sleep(args.wait)
            (data / "cmd/in.txt").write_text(f"start {args.place}\n")
            sent = time.monotonic()
        if booted_at is not None and args.place:
            out = data / "cmd/out.txt"
            results = out.read_text(errors="replace") if out.exists() else ""
            m = re.findall(
                r"ok level #x[0-9a-f]+ symbol (\S+) target-state (.*)", results
            )
            if results.rstrip().endswith("busy a level is loading, try again"):
                # sent while a level loads: again, once the command file is taken
                if not (data / "cmd/in.txt").exists():
                    with open(out, "a") as f:
                        f.write("(resent)\n")
                    (data / "cmd/in.txt").write_text(f"start {args.place}\n")
                    sent = time.monotonic()
                continue
            # in play: target-continue still waits for the continue point's levels, and
            # target-title-play is the title screen's Jak, before the start took
            if (
                m
                and m[-1][0] != "#f"
                and re.search(r"target-(?!continue|title)", m[-1][1])
            ):
                level = m[-1]
                print(
                    f"{time.monotonic() - start:.0f} s: in level {level[0]}, {level[1]}"
                )
                reached_at = time.monotonic()
                continue
            if time.monotonic() - sent > 5 and not (data / "cmd/in.txt").exists():
                (data / "cmd/in.txt").write_text("level\n")
                sent = time.monotonic()
    if proc.poll() is None:
        # done early: stop this VPK's Vita3K (vita3k-run.sh then collects the logs)
        subprocess.run(["pkill", "-TERM", "-f", f"Vita3K.*{vpk}"])
    proc.wait()
    os.close(run_log)
    run_out = (OUT.parent / f"{title}-run.txt").read_text(errors="replace")
    took = time.monotonic() - start
    log = OUT / f"{game}.log"
    text = log.read_text(errors="replace") if log.exists() else ""
    boot = (
        (OUT / "boot.log").read_text(errors="replace")
        if (OUT / "boot.log").exists()
        else ""
    )
    for line in boot.splitlines():
        if (
            "heartbeat" not in line
            and "IOP threads" not in line
            and "[trace]" not in line
        ):
            print(f"boot.log: {line}")
    for b in re.findall(r"\[vita\] call to .*", text)[:10]:
        print(f"jak1.log: {b}")
    objs = len(re.findall(r"link finish: ", text))
    print(
        f"Vita3K ran {took:.0f} s; {objs} objects linked; log in {OUT.relative_to(ROOT)}"
    )
    ok = booted_at is not None and (not args.place or level is not None)
    if display:
        # OpenGL errors (glGetError at each frame, game/vita/vita_display.cpp)
        gl_errors = re.findall(r".*\[vita\] OpenGL error.*", text)
        for line in gl_errors[:10]:
            print(f"jak1.log: {line}")
        print(f"OpenGL errors in the log: {len(gl_errors)}")
        # shaders libshacccg can't compile (those Jak 1 doesn't draw with, so far)
        failed = sorted(set(re.findall(r"Failed to link shader (\S+):", text)))
        print(f"shaders that didn't compile: {', '.join(failed) or 'none'}")
        shot = OUT / "screenshot.png"
        print(f"screenshot: {shot.relative_to(ROOT) if shot.exists() else 'none'}")
        if gl_errors or (ok and not shot.exists()):
            ok = False
    if ok:
        print(
            "OK" + (f": {args.place} reached, level {level[0]}" if args.place else "")
        )
        return 0
    tail = [line for line in text.splitlines() if "OVERLORD" not in line][-15:]
    print("\n".join(tail))
    print(run_out[-2000:])
    print(
        "FAIL: "
        + (
            "no '" + args.expect + "' in the log"
            if booted_at is None
            else "no level"
            if args.place and level is None
            else "OpenGL errors or no screenshot"
        )
    )
    return 1


if __name__ == "__main__":
    sys.exit(main())
