"""Boot Jak 1 on the desktop build without a display and check that it reaches gameplay.

For each continue point, gk boots the game in debug mode (-boot -fakeiso -debug, --no-display),
and a goalc REPL connected to it starts play there. The REPL then asks the game every second which
level the player is in (level-get-target-inside) and in what state. The run passes when the player
is in the continue point's level (the name before the first "-"), and still is, with gk running,
a few seconds later. The levels the game reports entering (GAMEPLAY: enter) are listed too.
Continue points are in goal_src/jak1/engine/level/level-info.gc; the default is training-start
(Geyser Rock). Without a display the game isn't held to 60 fps, and runs about 12 times faster
than real time on an M-series Mac.

Each run gets its own listener port and config folder, so it doesn't touch the player's settings
or saves, or another game running on this machine. goalc resets its target when it exits normally,
so the REPL is killed instead. Logs go to out/desktop-smoke/<place>/.

    python3 vita/scripts/desktop-smoke.py [--timeout 120] [place ...]

Exit status: 0 when every place reached gameplay.
"""

import argparse
import pathlib
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
GAME_ARGS = ["-boot", "-fakeiso", "-debug"]
ENTER = re.compile(r"GAMEPLAY: enter ([a-z0-9-]+)")
# Where the player is and what they're doing, which the REPL asks the game for
PROBE = (
    '(if *target* (format #t "SMOKE ~A ~A~%" (-> (level-get-target-inside *level*) name)'
    " (-> *target* next-state name)))"
)
WHERE = re.compile(r"SMOKE ([a-z0-9-]+) ([a-z0-9-]+)")
# The kernel prints this once it has loaded the game and listens for a REPL
READY = "kernel: machine started"
FATAL = re.compile(r"\[die\]|Segmentation fault|SIGSEGV|unhandled exception|Abort", re.IGNORECASE)


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def wait_for(done, timeout: float) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if done():
            return True
        time.sleep(0.5)
    return False


def kill(process: subprocess.Popen | None) -> None:
    if process and process.poll() is None:
        process.send_signal(signal.SIGKILL)
        process.wait()


def run_place(args, place: str) -> bool:
    out = args.out / place
    out.mkdir(parents=True, exist_ok=True)
    gk_log, repl_log = out / "gk.log", out / "goalc.log"
    port = free_port()
    config = tempfile.mkdtemp(prefix="desktop-smoke-")
    gk_cmd = [str(args.gk), "--disable-ansi", "--no-display", "--game", "jak1", f"--port={port}"]
    gk_cmd += ["--proj-path", str(ROOT), "--config-path", config, "--", *GAME_ARGS]
    start = time.monotonic()
    with open(gk_log, "w") as log:
        gk = subprocess.Popen(gk_cmd, stdout=log, stderr=subprocess.STDOUT, cwd=ROOT)
    repl = None
    try:
        listening = wait_for(
            lambda: gk.poll() is not None or READY in gk_log.read_text(errors="replace"),
            args.timeout,
        )
        if not listening or gk.poll() is not None:
            print(f"{place}: gk didn't finish booting (exit {gk.poll()}), see {gk_log}")
            return False
        commands = [
            "(mi)",  # loads the game's types, so the start command compiles
            f'(lt "127.0.0.1" {port})',
            f'(start \'play (get-continue-by-name *game-info* "{place}"))',
        ]
        with open(repl_log, "w") as log:
            repl = subprocess.Popen(
                [str(args.goalc), "-g", "jak1", "--proj-path", str(ROOT), "--disable-ansi"],
                stdin=subprocess.PIPE,
                stdout=log,
                stderr=subprocess.STDOUT,
                text=True,
                cwd=ROOT,
            )
        assert repl.stdin is not None
        repl.stdin.write("\n".join(commands) + "\n")
        repl.stdin.flush()
        level = place.split("-")[0]

        def logs() -> str:
            # once the REPL connects, the game's prints go to it instead of gk's output
            return gk_log.read_text(errors="replace") + repl_log.read_text(errors="replace")

        def where() -> tuple[str, str] | None:
            found = WHERE.findall(logs())
            return found[-1] if found else None

        def poll(done) -> bool:
            # goalc also only shows what the game prints while it handles a form
            repl.stdin.write(PROBE + "\n")
            repl.stdin.flush()
            time.sleep(1)
            return gk.poll() is not None or done()

        def arrived() -> bool:
            return (where() or ("", ""))[0] == level

        wait_for(lambda: poll(arrived), args.timeout)
        took = time.monotonic() - start
        # let it play a little, so a crash right after arriving shows up
        if arrived():
            wait_for(lambda: poll(lambda: False), args.settle)
        text = logs()
        here = where()
        running = gk.poll() is None
        fatal = len(FATAL.findall(text))
        connected = "Got version" in repl_log.read_text(errors="replace")
        ok = running and arrived() and fatal == 0
        entered = ",".join(dict.fromkeys(ENTER.findall(text))) or "-"
        print(
            f"{place}: {'ok' if ok else 'FAIL'} in {took:.0f} s:"
            f" level={here[0] if here else '-'} state={here[1] if here else '-'}"
            f" running={'yes' if running else 'no'} repl={'yes' if connected else 'no'}"
            f" fatal={fatal} entered={entered}",
            flush=True,
        )
        return ok
    finally:
        kill(repl)
        kill(gk)
        shutil.rmtree(config, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("places", nargs="*", default=["training-start"])
    parser.add_argument("--gk", type=pathlib.Path, default=ROOT / "build/Release/bin/game/gk")
    parser.add_argument(
        "--goalc", type=pathlib.Path, default=ROOT / "build/Release/bin/goalc/goalc"
    )
    parser.add_argument("--out", type=pathlib.Path, default=ROOT / "out/desktop-smoke")
    parser.add_argument("--timeout", type=float, default=180, help="seconds per step")
    parser.add_argument("--settle", type=float, default=10, help="seconds to play after entering")
    args = parser.parse_args()
    results = [run_place(args, place) for place in args.places]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
