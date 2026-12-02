"""Start play at every Jak 1 continue point on the Vita runtime in Vita3K; check each level loads.

Runs out/build/Release-vita/game/opengoal.vpk (mise run vita:runtime) with the data bundle
(mise run vita:data) in Vita3K without a display (--display: with it), in one Vita3K session for
all places: once the title screen is up, it sends `start <place>` through the command channel
(game/vita/vita_commands.cpp) for each continue point of goal_src/jak1/engine/level/level-info.gc
in turn, asks for the level's status (`method *level* 25 '<level>`, level-status) and the player's
level and state (`level`) until the level is active, and lets each place run --settle seconds of
game time (60 frames a second; without the display the game runs as fast as Vita3K goes, several
hundred frames a second, so that takes a few seconds) once it is. A place passes when:

- its level becomes active within --timeout seconds of the start (at least a second of game time
  after it: before that, the level that's active can be the place's level from before the start),
  and the player (if the place has one) is in one of the two levels the continue point loads
  (village1-demo-convo, in village1, has the player inside misty's bounds);
- the game's log (jak1.log) shows no assert, heap overrun, OpenGL error or call to a function
  without native code, and the runtime is still running;
- Vita3K's log shows no read or write outside the Vita's memory (a Vita would fault there).

When the runtime stops (an abort or a crash), the place fails and Vita3K starts again for the
next one. The logs of each place go to out/vita/suite/<place>.log.

--game jak2 runs out/build/Release-vita-jak2/game/opengoal.vpk (vita:runtime --game jak2) with its
bundle (vita:data --game jak2), args-jak2.txt and log/jak2.log, over the places of
goal2c-mixed.py's Jak 2 suite (any continue point of goal_src/jak2/engine/level/level-info.gc can
be named). A place's levels are those its continue point wants (up to six), the level status is
level-group's method 28, and the logs go to out/vita/suite-jak2/.

--game jak3 --tasks starts Jak 3's story tasks instead (game-task.gc's tasks with a play continue
point, arena-training-1 to desert-final-boss), each with the game's progress up to it: before the
start it sends `call play-task <task> 'debug 'play`, as the debug menu's play does (the game's state
reset and the task's nodes up to its play node closed), then starts the task's continue point.
Without task names it leaves out JAK3_TASKS_SKIPPED, which fail on the desktop too.

    python3 vita/scripts/vita-suite.py [--game jak1] [--settle 10] [--display] [place ...]
    python3 vita/scripts/vita-suite.py --game jak3 --tasks [task ...]

Exit status: 0 when every place passed.
"""

import argparse
import importlib.util
import os
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out/vita/suite"
LEVEL_INFO = ROOT / "goal_src/jak1/engine/level/level-info.gc"
# --game: the VPK's preset, the output folder, the args file, level-group's level-status method
# (Jak 3's level-status? takes a second argument: 'ignore-borrow, the level's own status)
GAMES = {
    "jak1": ("Release-vita", "suite", "args.txt", 25),
    "jak2": ("Release-vita-jak2", "suite-jak2", "args-jak2.txt", 28),
    "jak3": ("Release-vita-jak3", "suite-jak3", "args-jak3.txt", 26),
}
GAME = "jak1"
CONTINUE = re.compile(
    r"'continue-point\s+:name \"([a-z0-9-]+)\"\s+:level '([a-z0-9-]+)(.*?):lev0 '([a-z0-9-]+)"
    r".*?:lev1 (?:'([a-z0-9-]+)|#f)",
    re.DOTALL,
)
# levels of level-info.gc that aren't in the game's data (no DGO on the disc)
NOT_ON_DISC = {"halfpipe", "test-zone"}
# what fails a place in the game's log and in Vita3K's (Jak 2's kernel also says "dkernel: ... (this
# is okay)" when a level's object defines a type the game already had)
GAME_ERRORS = re.compile(
    r"Message: \[ERROR\]|dkernel: (?!.*\(this is okay\))|has overrun heap"
    r"|\[vita\] call to .* without native code|\[vita\] OpenGL error"
)
# the display's memory line (vita_display.cpp log_gl_memory, every 1800 frames)
MEMORY = re.compile(
    r"\[vita\] memory \([^)]*\): heap used (\d+) MB of (\d+) MB \(largest free block (\d+) MB\)"
)
VITA3K_ERRORS = re.compile(r"Invalid (read|write) at")
TITLE = "GAMEPLAY: enter title"


def places() -> list[tuple[str, str, set[str]]]:
    """(continue point, its level, the levels it loads (lev0, lev1)) in level-info.gc's order."""
    if GAME in ("jak2", "jak3"):
        return jak2_places()
    found = CONTINUE.findall(LEVEL_INFO.read_text())
    return [(p, lev, {l0, l1} - {""}) for p, lev, _, l0, l1 in found if lev not in NOT_ON_DISC]


def jak2_places() -> list[tuple[str, str, set[str]]]:
    """Jak 2's (or 3's) continue points: (name, level, the levels its :want list loads), the
    suite's places first (goal2c-mixed.py's JAK2_SUITE_PLACES or JAK3_SUITE_PLACES, the default),
    then the others."""
    text = (ROOT / f"goal_src/{GAME}/engine/level/level-info.gc").read_text()
    found = {}
    for block in text.split("'continue-point")[1:]:
        m = re.search(r':name "([a-z0-9-]+)"\s+:level \'([a-z0-9-]+)', block)
        if m and m.group(1) not in found:
            want = re.search(r":want (.*?)\n\s+\)", block, re.DOTALL)
            loads = set(re.findall(r":name '([a-z0-9-]+)", want.group(1) if want else ""))
            found[m.group(1)] = (m.group(1), m.group(2), loads | {m.group(2)})
    suite = suite_places_jak2()
    return [found[p] for p in suite if p in found] + [v for k, v in found.items() if k not in suite]


# Story tasks the whole run leaves out (naming one still runs it): their debug-menu play fails on
# the desktop too, with goalc's code. factory-assault's progress loads lfaccar, whose faccar DGO
# overruns its level heap by 44,448 bytes and the kernel stops.
JAK3_TASKS_SKIPPED = {"factory-assault"}


def jak3_tasks() -> list[tuple[int, str, str]]:
    """Jak 3's story tasks with a play continue point: (game-task value, name, continue point), in
    game-task.gc's order (its game-task-info array is indexed by the game-task enum)."""
    text = (ROOT / "goal_src/jak3/engine/game/task/game-task.gc").read_text()
    tasks = []
    for i, block in enumerate(text.split("(new 'static 'game-task-info")[1:]):
        name = re.search(r':name "([a-z0-9-]+)"', block)
        cont = re.search(r':play-continue (?:"|\'\(")([a-z0-9-]+)"', block)
        if name and cont:
            tasks.append((i, name.group(1), cont.group(1)))
    # the story: the side missions (bbush) come after desert-final-boss
    last = next(i for i, (_, n, _) in enumerate(tasks) if n == "desert-final-boss")
    return tasks[: last + 1]


def suite_places_jak2() -> list[str]:
    spec = importlib.util.spec_from_file_location("mixed", ROOT / "vita/scripts/goal2c-mixed.py")
    mixed = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mixed)
    return list(mixed.JAK3_SUITE_PLACES if GAME == "jak3" else mixed.JAK2_SUITE_PLACES)


class Vita3K:
    """One Vita3K session of the runtime, driven through the command channel."""

    def __init__(self, state: pathlib.Path, vpk: pathlib.Path, out: pathlib.Path):
        self.base = state / "Library/Application Support/Vita3K/Vita3K"
        self.data = self.base / "fs/ux0/data/opengoal"
        self.vpk = vpk
        self.out = out
        for f in (self.data / "cmd/in.txt", self.data / "cmd/out.txt"):
            f.unlink(missing_ok=True)
        (self.data / "cmd").mkdir(parents=True, exist_ok=True)
        env = dict(os.environ, OG_VITA3K_STATE=str(state))
        cmd = [str(ROOT / "vita/tools/vita3k-run.sh"), str(vpk), "--timeout", "100000"]
        cmd += ["--out", str(out), "--log", f"ux0:data/opengoal/log/{GAME}.log"]
        cmd += ["--log", "ux0:data/opengoal/log/boot.log"]
        self.run_log = open(out.parent / f"{out.name}-run.txt", "w")  # noqa: SIM115 (closed in stop)
        self.proc = subprocess.Popen(cmd, env=env, stdout=self.run_log, stderr=subprocess.STDOUT)

    def running(self) -> bool:
        return self.proc.poll() is None

    def why_stopped(self) -> str:
        """Why Vita3K stopped, from its output: an unhandled exception on the host, such as
        MoltenVK's lost Vulkan device, which isn't the game's doing."""
        p = self.out / "stdout.txt"
        text = p.read_text(errors="replace") if p.exists() else ""
        m = re.search(r"\[terminate_handler\]: (.*)", text)
        return f"Vita3K stopped: {m.group(1).strip()}" if m else "Vita3K stopped"

    def game_log(self) -> str:
        p = self.data / f"log/{GAME}.log"
        return p.read_text(errors="replace") if p.exists() else ""

    def emu_log(self) -> str:
        p = self.base / "vita3k.log"
        return p.read_text(errors="replace") if p.exists() else ""

    def command(self, line: str, timeout: float = 15) -> str | None:
        """Sends one command and waits for its result (None if the runtime stopped or didn't
        answer)."""
        cmd_in = self.data / "cmd/in.txt"
        deadline = time.monotonic() + timeout
        while cmd_in.exists() and time.monotonic() < deadline and self.running():
            time.sleep(0.1)
        # only a result for this line: one for a command that timed out can come in later
        before = len(self.results())
        cmd_in.write_text(line + "\n")
        while time.monotonic() < deadline and self.running():
            for result in self.results()[before:]:
                sent, _, answer = result.partition("\n")
                if sent.strip() == line.strip():
                    return answer.strip()
            time.sleep(0.2)
        return None

    def frames(self) -> int | None:
        """Game frames (kernel dispatches) since boot."""
        m = re.search(r"ok frames (\d+)", self.command("frames") or "")
        return int(m.group(1)) if m else None

    def results(self) -> list[str]:
        """out.txt's results: each the command line, then its answer."""
        cmd_out = self.data / "cmd/out.txt"
        text = cmd_out.read_text(errors="replace") if cmd_out.exists() else ""
        return re.split(r"^> ", text, flags=re.MULTILINE)[1:]

    def stop(self) -> None:
        if self.running():
            self.proc.terminate()
        self.proc.wait()
        self.run_log.close()


def wait_title(v: Vita3K, timeout: float) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and v.running():
        if TITLE in v.game_log():
            return True
        time.sleep(0.5)
    return False


def jak2_level_loading(v: Vita3K) -> bool:
    """Is some level of Jak 2's (or 3's) *level* between its load's start and its birth?"""
    # Jak 2: method 29 is load-in-progress? (it ignores the argument); Jak 3: method 10,
    # level-get-with-status, a level or #f
    method = 10 if GAME == "jak3" else 29
    for status in ("loading", "loading-bt", "loading-done", "login"):
        r = v.command(f"method *level* {method} '{status}")
        if r is None or not r.startswith("ok") or not r.rstrip().endswith("#f"):
            return True
    return False


def check_place(
    v: Vita3K, place: str, level: str, loads: set[str], args, task: int | None = None
) -> tuple[bool, str]:
    game0, emu0 = len(v.game_log()), len(v.emu_log())
    t0 = time.monotonic()
    while True:  # start answers busy while a level loads
        if GAME in ("jak2", "jak3") and jak2_level_loading(v):
            # Jak 2 links a DGO's code before it sets loading-level (start's busy check): not in
            # the middle of a load
            if not v.running():
                return False, v.why_stopped()
            if time.monotonic() - t0 > args.timeout:
                return False, "a level stayed loading"
            time.sleep(1)
            continue
        if GAME in ("jak2", "jak3"):
            # The title's intro scene (title-disk-intro): a start while it plays kills the title
            # level under it, and the scene's cleanup (load-state's restore-load-state-and-cleanup)
            # then calls the dead level's code and sends the game back to the title. Stopped
            # first, while its level is still there.
            v.command("call kill-by-type scene-player *active-pool*")
        if GAME == "jak3":
            # A task the place before failed (nstb's hover run, while the suite was at templex)
            # leaves a resetter that sends the player back to the task's continue point after
            # the start (templea-start ended in nsta-cave): stopped too.
            v.command("call kill-by-type resetter *active-pool*")
            # and the missions running: one the place before started can fail once the player
            # is elsewhere (deserth's: "lose", and from then on no player state at any start)
            v.command("call kill-by-type-inherited task-manager *active-pool*")
            # A resetter stopped while it showed a failed mission leaves the game frozen (it sets
            # the master mode to 'freeze and would set it back): the next start's player then
            # never runs (deserth-start's mission failed, and deswalk-start's player had no state).
            v.command("call set-master-mode 'game")
        if task is not None:
            # The player goes first: play-task changes what levels the game wants, and the one
            # the last task left the player in can leave before start kills the player (the
            # desert beast battle's turret: target-turret's code called after desbattl left).
            v.command("call stop 'play")
            # the game's progress up to the task (its continue point comes back as a string)
            t = v.command(f"call play-task {task} 'debug 'play")
            if t is None or not t.startswith("ok") or f'"{place}"' not in t:
                return False, f"play-task {task}: {t}"
        r = v.command(f"start {place}")
        if r is None and not v.running():
            return False, f"no answer to start ({v.why_stopped()})"
        # no answer in 15 s while the runtime runs: the first command after boot can wait that
        # long for the title's loads on a loaded machine; ask again, as for busy
        if r is not None and not r.startswith("busy"):
            break
        if time.monotonic() - t0 > args.timeout:
            return False, "start stayed busy" if r else "no answer to start"
        time.sleep(1)
    if not r.startswith("ok"):
        return False, f"start: {r}"
    f0 = v.frames() or 0
    status, where, active_at = "-", "-", None
    while time.monotonic() - t0 < args.timeout and v.running():
        time.sleep(0.3)
        extra = " 'ignore-borrow" if GAME == "jak3" else ""
        r = v.command(f"method *level* {GAMES[GAME][3]} '{level}{extra}")
        m = re.search(r"symbol (\S+)", r or "")
        status = m.group(1) if m else (r or "-")
        r = v.command("level")
        m = re.search(
            r"level #x[0-9a-f]+ symbol (\S+) target-state (.*)|level (#f) target", r or ""
        )
        where = f"{m.group(1) or m.group(3)} {m.group(2) or ''}".strip() if m else (r or "-")
        player_level = m.group(1) if m else None
        # a second of game time after the start: a place in the level that was already active
        # is a new start only then (Jak 3 loads some levels under another name: wasall-start
        # wants desert-game, and the player is in desert)
        in_loads = player_level in loads | {None} or any(
            name.startswith(f"{player_level}-") for name in loads
        )
        # (a player without a state hasn't started: the game is stuck)
        if status == "active" and in_loads and not (player_level and where.endswith("#f")):
            f = v.frames()
            if f is not None and f - f0 >= 60:
                active_at = time.monotonic() - t0
                break
        if GAME == "jak3" and status.rstrip().endswith("#f") and time.monotonic() - t0 > 3:
            # Jak 3's level-status? answers for a level and the city levels it borrows (ctyinda,
            # the rail levels...): #f while one of those isn't loaded, though the level itself is
            # in. Then the level is in *level* (level-get, method 9) and the game entered it.
            # A place's level that isn't physical (desrally: the race is in the desert) is never
            # in: then the player is in one of the levels the place wants.
            r = v.command(f"method *level* 9 '{level}")
            entered = f"GAMEPLAY: enter {level}" in v.game_log()[game0:]
            if r and r.startswith("ok") and not r.rstrip().endswith("#f") and entered:
                status = "in *level*, entered"
                active_at = time.monotonic() - t0
                break
            if player_level and player_level != level and in_loads and not where.endswith("#f"):
                status = f"not physical, player in {player_level}"
                active_at = time.monotonic() - t0
                break
    if active_at is None:
        if not v.running():
            return False, f"the runtime stopped ({v.why_stopped()}): level {level} {status}"
        return False, f"level {level} {status}, player {where} after {args.timeout:.0f} s"
    # --settle seconds of game time, within a real-time limit (with the display, 60 frames a
    # second are real time too)
    f_active = v.frames() or f0
    settle_end = time.monotonic() + max(30, 3 * args.settle)
    while time.monotonic() < settle_end and v.running():
        f = v.frames()
        if f is not None and f - f_active >= args.settle * 60:
            break
        time.sleep(0.5)
    game, emu = v.game_log()[game0:], v.emu_log()[emu0:]
    errors = GAME_ERRORS.findall(game)
    bad_access = len(VITA3K_ERRORS.findall(emu))
    note = f"active after {active_at:.0f} s, player {where}"
    mem = MEMORY.findall(game)
    if mem:
        used, arena = max(int(u) for u, _, _ in mem), max(int(a) for _, a, _ in mem)
        note += f"; heap <= {used}/{arena} MB, largest free >= {min(int(f) for _, _, f in mem)} MB"
    if not v.running():
        return False, note + "; the runtime stopped"
    if errors:
        lines = [line for line in game.splitlines() if GAME_ERRORS.search(line)]
        return False, note + f"; {len(lines)} errors in {GAME}.log: {lines[0][:120]}"
    if bad_access:
        first = next(line for line in emu.splitlines() if VITA3K_ERRORS.search(line))
        return False, note + f"; {bad_access} invalid accesses: {first[-110:]}"
    return True, note


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("places", nargs="*", help="continue points (default: all of level-info.gc)")
    ap.add_argument("--game", choices=list(GAMES), default="jak1")
    ap.add_argument("--vpk", default="", help="default: the game's opengoal.vpk")
    ap.add_argument("--timeout", type=float, default=60, help="seconds for a level to load")
    ap.add_argument(
        "--settle", type=float, default=10, help="seconds of game time to run once it's active"
    )
    ap.add_argument("--boot-timeout", type=float, default=120, help="seconds to the title")
    ap.add_argument("--display", action="store_true", help="with the display (default: without)")
    ap.add_argument(
        "--tasks",
        action="store_true",
        help="Jak 3: start the story's tasks (the places are task names) with their progress",
    )
    ap.add_argument(
        "--headless-fps",
        type=int,
        default=-1,
        help="without the display: the runtime's --headless-fps (default 60 for Jak 3, else 0: "
        "unpaced)",
    )
    ap.add_argument(
        "--out", default="", help="output folder (default out/vita/suite): one per run at a time"
    )
    args = ap.parse_args()
    global GAME, OUT
    GAME = args.game
    preset, out_name, args_name, _ = GAMES[GAME]
    OUT = pathlib.Path(args.out).resolve() if args.out else ROOT / "out/vita" / out_name
    args.vpk = args.vpk or str(ROOT / f"out/build/{preset}/game/opengoal.vpk")
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    state = pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))
    data = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    if not (data / f"out/{GAME}/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    # (label, continue point, its level, the levels it loads, the task or None)
    todo = [(p, p, lev, loads, None) for p, lev, loads in places()]
    if args.tasks:
        if GAME != "jak3":
            sys.exit("error: --tasks is for Jak 3")
        conts = {p: (lev, loads) for _, p, lev, loads, _ in todo}
        tasks = [t for t in jak3_tasks() if t[2] in conts]
        if args.places:
            missing = [p for p in args.places if p not in {n for _, n, _ in tasks}]
            if missing:
                sys.exit(f"error: not story tasks: {' '.join(missing)}")
            tasks = [t for t in tasks if t[1] in args.places]
        else:
            tasks = [t for t in tasks if t[1] not in JAK3_TASKS_SKIPPED]
        todo = [(name, c, *conts[c], i) for i, name, c in tasks]
    elif GAME in ("jak2", "jak3") and not args.places:
        suite = set(suite_places_jak2())
        todo = [t for t in todo if t[0] in suite]
    elif args.places:
        known = {t[0]: t for t in todo}
        missing = [p for p in args.places if p not in known]
        if missing:
            sys.exit(f"error: not continue points: {' '.join(missing)}")
        todo = [known[p] for p in args.places]
    # args.txt: the default command line, without the display unless --display. Jak 3 without the
    # display runs at 60 frames a second, not as fast as it can: its overlord streams the music
    # in real time, and at 300 frames a second ctygenb-start's levels never finished loading
    fps = args.headless_fps if args.headless_fps >= 0 else 60 if GAME == "jak3" else 0
    paced = f" --headless-fps {fps}" if fps else ""
    (data / args_name).write_text("+\n" if args.display else f"+ --no-display{paced}\n")
    OUT.mkdir(parents=True, exist_ok=True)
    vpk = pathlib.Path(args.vpk).resolve()
    start = time.monotonic()
    results = []
    v = None
    session = 0
    try:
        for label, place, level, loads, task in todo:
            if v is None or not v.running():
                if v is not None:
                    v.stop()
                session += 1
                v = Vita3K(state, vpk, OUT / f"session{session}")
                if not wait_title(v, args.boot_timeout):
                    results.append((label, False, "didn't reach the title"))
                    print(f"suite: {label:24} FAIL didn't reach the title", flush=True)
                    v.stop()
                    v = None
                    continue
            t = time.monotonic()
            game0 = len(v.game_log())
            ok, note = check_place(v, place, level, loads, args, task)
            if task is not None:
                note = f"{place}: {note}"
            (OUT / f"{label}.log").write_text(v.game_log()[game0:])
            results.append((label, ok, note))
            took = time.monotonic() - t
            print(f"suite: {label:24} {'ok  ' if ok else 'FAIL'} {took:4.0f} s  {note}", flush=True)
            if not ok and v.running():
                # what failed can stay broken (a level that never finishes loading, a process
                # left running code its level took with it): the next place gets a new session
                v.stop()
                v = None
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
