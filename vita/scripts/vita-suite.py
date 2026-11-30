"""Start play at every Jak 1 continue point on the Vita runtime in Vita3K; check each level loads.

Runs out/build/Release-vita/game/opengoal.vpk (mise run vita:runtime) with the data bundle
(mise run vita:data) in Vita3K without a display (--display: with it), in one Vita3K session for
all places: once the title screen is up, it sends `start <place>` through the command channel
(game/vita/vita_commands.cpp) for each continue point of goal_src/jak1/engine/level/level-info.gc
in turn, asks for the level's status (`method *level* 25 '<level>`, level-status) and the player's
level and state (`level`) every second, and lets each place run --settle seconds once its level is
active. A place passes when:

- its level becomes active within --timeout seconds of the start, and the player (if the place has
  one) is in one of the two levels the continue point loads (village1-demo-convo, in village1,
  has the player inside misty's bounds);
- the game's log (jak1.log) shows no assert, heap overrun or call to a function without native
  code, and the runtime is still running;
- Vita3K's log shows no read or write outside the Vita's memory (a Vita would fault there).

When the runtime stops (an abort or a crash), the place fails and Vita3K starts again for the
next one. The logs of each place go to out/vita/suite/<place>.log.

    python3 vita/scripts/vita-suite.py [--settle 10] [place ...]

Exit status: 0 when every place passed.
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
OUT = ROOT / "out/vita/suite"
LEVEL_INFO = ROOT / "goal_src/jak1/engine/level/level-info.gc"
CONTINUE = re.compile(
    r"'continue-point\s+:name \"([a-z0-9-]+)\"\s+:level '([a-z0-9-]+)(.*?):lev0 '([a-z0-9-]+)"
    r".*?:lev1 (?:'([a-z0-9-]+)|#f)",
    re.DOTALL,
)
# levels of level-info.gc that aren't in the game's data (no DGO on the disc)
NOT_ON_DISC = {"halfpipe", "test-zone"}
# what fails a place in the game's log and in Vita3K's
GAME_ERRORS = re.compile(
    r"Message: \[ERROR\]|dkernel: |has overrun heap|\[vita\] call to .* without native code"
)
VITA3K_ERRORS = re.compile(r"Invalid (read|write) at")
TITLE = "GAMEPLAY: enter title"


def places() -> list[tuple[str, str, set[str]]]:
    """(continue point, its level, the levels it loads (lev0, lev1)) in level-info.gc's order."""
    found = CONTINUE.findall(LEVEL_INFO.read_text())
    return [(p, lev, {l0, l1} - {""}) for p, lev, _, l0, l1 in found if lev not in NOT_ON_DISC]


class Vita3K:
    """One Vita3K session of the runtime, driven through the command channel."""

    def __init__(self, state: pathlib.Path, vpk: pathlib.Path, out: pathlib.Path):
        self.base = state / "Library/Application Support/Vita3K/Vita3K"
        self.data = self.base / "fs/ux0/data/opengoal"
        self.vpk = vpk
        for f in (self.data / "cmd/in.txt", self.data / "cmd/out.txt"):
            f.unlink(missing_ok=True)
        (self.data / "cmd").mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, OG_VITA3K_STATE=str(state))
        cmd = [str(ROOT / "vita/tools/vita3k-run.sh"), str(vpk), "--timeout", "100000"]
        cmd += ["--out", str(out), "--log", "ux0:data/opengoal/log/jak1.log"]
        cmd += ["--log", "ux0:data/opengoal/log/boot.log"]
        self.run_log = open(out.parent / f"{out.name}-run.txt", "w")  # noqa: SIM115 (closed in stop)
        self.proc = subprocess.Popen(cmd, env=env, stdout=self.run_log, stderr=subprocess.STDOUT)
        self.answered = 0  # results read from out.txt

    def running(self) -> bool:
        return self.proc.poll() is None

    def game_log(self) -> str:
        p = self.data / "log/jak1.log"
        return p.read_text(errors="replace") if p.exists() else ""

    def emu_log(self) -> str:
        p = self.base / "vita3k.log"
        return p.read_text(errors="replace") if p.exists() else ""

    def command(self, line: str, timeout: float = 15) -> str | None:
        """Sends one command and waits for its result (None if the runtime stopped or didn't
        answer)."""
        cmd_in, cmd_out = self.data / "cmd/in.txt", self.data / "cmd/out.txt"
        deadline = time.monotonic() + timeout
        while cmd_in.exists() and time.monotonic() < deadline and self.running():
            time.sleep(0.1)
        cmd_in.write_text(line + "\n")
        while time.monotonic() < deadline and self.running():
            text = cmd_out.read_text(errors="replace") if cmd_out.exists() else ""
            results = re.split(r"^> ", text, flags=re.MULTILINE)[1:]
            if len(results) > self.answered:
                self.answered = len(results)
                return results[-1].split("\n", 1)[1].strip()
            time.sleep(0.2)
        return None

    def stop(self) -> None:
        if self.running():
            subprocess.run(["pkill", "-TERM", "-f", f"Vita3K.*{self.vpk}"])
        self.proc.wait()
        self.run_log.close()


def wait_title(v: Vita3K, timeout: float) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and v.running():
        if TITLE in v.game_log():
            return True
        time.sleep(0.5)
    return False


def check_place(v: Vita3K, place: str, level: str, loads: set[str], args) -> tuple[bool, str]:
    game0, emu0 = len(v.game_log()), len(v.emu_log())
    t0 = time.monotonic()
    while True:  # start answers busy while a level loads
        r = v.command(f"start {place}")
        if r is None:
            return False, "no answer to start (runtime stopped)"
        if not r.startswith("busy"):
            break
        if time.monotonic() - t0 > args.timeout:
            return False, "start stayed busy"
        time.sleep(1)
    if not r.startswith("ok"):
        return False, f"start: {r}"
    status, where, active_at = "-", "-", None
    while time.monotonic() - t0 < args.timeout and v.running():
        time.sleep(1)
        r = v.command(f"method *level* 25 '{level}")
        m = re.search(r"symbol (\S+)", r or "")
        status = m.group(1) if m else (r or "-")
        r = v.command("level")
        m = re.search(
            r"level #x[0-9a-f]+ symbol (\S+) target-state (.*)|level (#f) target", r or ""
        )
        where = f"{m.group(1) or m.group(3)} {m.group(2) or ''}".strip() if m else (r or "-")
        player_level = m.group(1) if m else None
        # at least 3 s after the start: a place in the level that's already active is a new start
        if status == "active" and time.monotonic() - t0 > 3 and player_level in loads | {None}:
            active_at = time.monotonic() - t0
            break
    if active_at is None:
        return False, f"level {level} {status}, player {where} after {args.timeout:.0f} s"
    settle_end = time.monotonic() + args.settle
    while time.monotonic() < settle_end and v.running():
        time.sleep(0.5)
    game, emu = v.game_log()[game0:], v.emu_log()[emu0:]
    errors = GAME_ERRORS.findall(game)
    bad_access = len(VITA3K_ERRORS.findall(emu))
    note = f"active after {active_at:.0f} s, player {where}"
    if not v.running():
        return False, note + "; the runtime stopped"
    if errors:
        lines = [line for line in game.splitlines() if GAME_ERRORS.search(line)]
        return False, note + f"; {len(lines)} errors in jak1.log: {lines[0][:120]}"
    if bad_access:
        first = next(line for line in emu.splitlines() if VITA3K_ERRORS.search(line))
        return False, note + f"; {bad_access} invalid accesses: {first[-110:]}"
    return True, note


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("places", nargs="*", help="continue points (default: all of level-info.gc)")
    ap.add_argument("--vpk", default=str(VPK))
    ap.add_argument("--timeout", type=float, default=60, help="seconds for a level to load")
    ap.add_argument("--settle", type=float, default=10, help="seconds to run once it's active")
    ap.add_argument("--boot-timeout", type=float, default=120, help="seconds to the title")
    ap.add_argument("--display", action="store_true", help="with the display (default: without)")
    args = ap.parse_args()
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))
    data = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    if not (data / "out/jak1/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    todo = places()
    if args.places:
        known = {p: (p, lev, loads) for p, lev, loads in todo}
        missing = [p for p in args.places if p not in known]
        if missing:
            sys.exit(f"error: not continue points: {' '.join(missing)}")
        todo = [known[p] for p in args.places]
    # args.txt: the default command line, without the display unless --display
    (data / "args.txt").write_text("+\n" if args.display else "+ --no-display\n")
    OUT.mkdir(parents=True, exist_ok=True)
    vpk = pathlib.Path(args.vpk).resolve()
    start = time.monotonic()
    results = []
    v = None
    session = 0
    try:
        for place, level, loads in todo:
            if v is None or not v.running():
                if v is not None:
                    v.stop()
                session += 1
                v = Vita3K(state, vpk, OUT / f"session{session}")
                if not wait_title(v, args.boot_timeout):
                    results.append((place, False, "didn't reach the title"))
                    print(f"suite: {place:24} FAIL didn't reach the title", flush=True)
                    v.stop()
                    v = None
                    continue
            t = time.monotonic()
            game0 = len(v.game_log())
            ok, note = check_place(v, place, level, loads, args)
            (OUT / f"{place}.log").write_text(v.game_log()[game0:])
            results.append((place, ok, note))
            took = time.monotonic() - t
            print(f"suite: {place:24} {'ok  ' if ok else 'FAIL'} {took:4.0f} s  {note}", flush=True)
    finally:
        if v is not None:
            v.stop()
    failed = [p for p, ok, _ in results if not ok]
    print(
        f"suite: {len(results) - len(failed)} of {len(results)} places passed in "
        f"{time.monotonic() - start:.0f} s, {session} Vita3K session(s); logs in "
        f"{OUT.relative_to(ROOT)}" + (f"; failed: {' '.join(failed)}" if failed else "")
    )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
