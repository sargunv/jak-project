"""Ride Jak 1's flut flut and visit its bosses on the Vita runtime in Vita3K.

    mise run vita:mechanics                    # all of them
    mise run vita:mechanics klaww flutflut     # some

Each check boots the runtime in Vita3K (without a display unless --display), starts play at a
continue point (`start`) once the title is up, and plays the mechanic with pad input (`pad`) and
the game's own functions (`call`, `method`), as vita-play.py does:

- flutflut (snow-flut-flut): the flut flut waits until beach-flutflut is complete and the yellow
  eco switch (village3-button) is pressed. The check completes the first as a cell pickup does and
  closes the second's first stage (as playing those levels would), steers Jak to the bird, presses
  circle (the game's "press circle to use"), and checks he rides it (target-flut-*); it reports
  what x and the stick do then.
- klaww (ogre-start), gol-and-maia (finalboss-fight): the boss's process runs in its arena for
  --seconds of real time while Jak stands there, punching now and then. The fights wait for Jak
  (see BOSSES): this covers the bosses' setup and waiting states, not the fights.

A check passes when that happens and the game's log shows no assert, heap overrun or call to a
function without native code (vita-suite.py's checks). Logs and screenshots go to
out/vita/mechanics/<check>/. Exit status: 0 when every check passed.
"""

import argparse
import math
import pathlib
import re
import struct
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "vita/scripts"))
import vita_session  # noqa: E402

play_mod = __import__("vita-play")
suite = __import__("vita-suite")
OUT = ROOT / "out/vita/mechanics"

# game-task and task-status values (game-task-h.gc, task-control-h.gc)
TASK_BEACH_FLUTFLUT = 17
TASK_VILLAGE2_LEVITATOR = 103
TASK_VILLAGE3_BUTTON = 105
TASK_NEED_HINT = 2

# continue point, the boss's process. The fights themselves wait for Jak: Klaww until he's within
# 150 m of its far-pos up the trail (ogreboss.gc), Gol and Maia's robot until it's hit with yellow
# eco (robotboss.gc, robotboss-blue-wait). The dark eco plant (plant-boss, jungleb) isn't spawned
# at jungleb's only continue point, the top of the tower: Jak would have to go down to it.
BOSSES = {
    "klaww": ("ogre-start", "ogreboss"),
    "gol-and-maia": ("finalboss-fight", "robotboss"),
}
# Klaww's far-pos (all-types.gc: ogreboss, :offset-assert 272) and the range that starts the fight
KLAWW_FAR_POS = 272
KLAWW_RANGE_M = 150
CHECKS = ["flutflut", *BOSSES]


def start_play(p, place: str, timeout: float = 120) -> bool:
    s = p.s
    if not s.wait_log(suite.TITLE, 300):
        p.fail("no title screen")
        return False
    end = time.monotonic() + timeout
    while s.alive() and time.monotonic() < end:
        if not p.cmd(f"start {place}").startswith("busy"):
            break
        time.sleep(2)
    p.say(f"started {place}")
    while s.alive() and time.monotonic() < end:
        lev, state = p.level()
        if state.startswith("target-") and state not in (
            "target-continue",
            "target-title",
        ):
            p.say(f"in play: {lev}, {state}")
            p.wait_frames(60)
            return True
        time.sleep(2)
    p.fail(f"no play at {place}")
    return False


def flutflut(p) -> None:
    if not start_play(p, "snow-flut-flut"):
        return
    bits = struct.unpack("<I", struct.pack("<f", TASK_BEACH_FLUTFLUT))[0]
    p.say("beach-flutflut: " + p.cmd(f"method *game-info* 10 'fuel-cell #x{bits:x} #f"))
    # the bird checks the switch's need-hint stage (flutflut.gc, wait-for-start); Boggy Swamp's
    # bird checks the levitator's
    for task in (TASK_VILLAGE3_BUTTON, TASK_VILLAGE2_LEVITATOR):
        p.say(
            f"task {task}: "
            + p.cmd(f"call close-specific-task! {task} {TASK_NEED_HINT}")
        )
    bird = None
    end = time.monotonic() + 30
    while time.monotonic() < end and p.s.alive():
        bird = p.where("flutflut")
        if bird and bird[3] != "wait-for-start":
            break
        time.sleep(1)
    if not bird:
        p.fail("no flutflut")
        return
    p.say(f"flutflut at {bird[0]:.1f} {bird[1]:.1f} {bird[2]:.1f} ({bird[3]})")
    if bird[3] == "wait-for-start":
        p.fail("the flut flut still waits for its tasks")
        return
    p.shot("flutflut")
    # within 5 m the game says "press circle to use" (flutflut.gc, idle), once the hint is gone
    p.steer_to(bird[0], bird[2], 2.5)
    state = "-"
    for _ in range(10):
        p.press("circle", frames=4, wait=30)
        _, state = p.level()
        if state.startswith("target-flut"):
            break
    p.say(f"after circle by the bird: {state}")
    if not state.startswith("target-flut"):
        p.fail(f"Jak isn't riding the flut flut ({state})")
        return
    p.shot("riding")
    # x on the bird: it jumped in 1 of 5 runs (the one with the display); the others stayed in
    # target-flut-stance whether x came at once, every half second or after a second (cause not
    # found), so it's reported, not checked
    p.cmd("track 60")
    p.press("x", frames=10, wait=50)
    m = re.search(r"y (\S+) (\S+) states (\S+)", p.cmd("tracked"))
    p.say(f"x on the flut flut: states {m.group(3) if m else '-'}")
    start = p.pos()
    p.cmd("pad - 128 0 for 60")
    p.wait_frames(70)
    after = p.pos()
    if start and after:
        moved = math.dist((start[0], start[2]), (after[0], after[2]))
        p.say(
            f"stick forward 60 frames on the flut flut: moved {moved:.1f} m ({after[3]})"
        )


def boss(p, place: str, name: str, seconds: float) -> None:
    if not start_play(p, place):
        return
    states: list[str] = []
    if name == "ogreboss":
        m = re.search(
            r"floats (\S+) (\S+) (\S+)", p.cmd(f"peek ogreboss {KLAWW_FAR_POS} 3")
        )
        if m:
            far = [float(v) / 4096 for v in m.groups()]
            p.say(
                f"Klaww's far-pos {far[0]:.1f} {far[1]:.1f} {far[2]:.1f}; walking toward it"
            )
            p.steer_to(far[0], far[2], KLAWW_RANGE_M - 20, max_steps=60)
    end = time.monotonic() + seconds
    seen = 0
    while time.monotonic() < end and p.s.alive():
        w = p.where(name)
        if w:
            seen += 1
            if not states or states[-1] != w[3]:
                states.append(w[3])
                p.say(f"{name}: {w[3]} at {w[0]:.1f} {w[1]:.1f} {w[2]:.1f}")
        # Jak attacks now and then, toward nothing in particular
        p.press("square", frames=4, wait=20)
        time.sleep(1)
    p.shot(name)
    p.say(
        f"{name}: seen {seen} times, states {' '.join(states) or '-'}; Jak: {p.level()[1]}"
    )
    if not seen:
        p.fail(f"no {name} process at {place}")


def run(check: str, args) -> bool:
    out = OUT / check
    with vita_session.Session(
        out / "vita3k", timeout=args.timeout, screenshots=True
    ) as s:
        p = play_mod.Play(s)
        try:
            if check == "flutflut":
                flutflut(p)
            else:
                place, name = BOSSES[check]
                boss(p, place, name, args.seconds)
        finally:
            alive = s.alive()
            log = s.log()
    # after the title: the boot's own "dkernel: boot mode" lines aren't errors
    errors = suite.GAME_ERRORS.findall(log[max(0, log.find(suite.TITLE)) :])
    if errors:
        p.fail(f"{len(errors)} errors in the game's log, first: {errors[0]}")
    if not alive:
        p.fail("the runtime stopped")
    ok = not p.failures
    print(f"{check}: {'ok' if ok else 'FAIL'}", flush=True)
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument(
        "checks", nargs="*", help=f"some of {', '.join(CHECKS)} (default: all)"
    )
    ap.add_argument(
        "--seconds", type=float, default=60, help="real seconds a boss fight runs"
    )
    ap.add_argument(
        "--timeout", type=int, default=600, help="seconds Vita3K may run per check"
    )
    ap.add_argument(
        "--display", action="store_true", help="with the display (default: without)"
    )
    args = ap.parse_args()
    checks = args.checks or CHECKS
    unknown = [c for c in checks if c not in CHECKS]
    if unknown:
        sys.exit(f"unknown checks: {unknown}")
    args_txt = vita_session.data_dir() / "args.txt"
    old_args = args_txt.read_text() if args_txt.exists() else None
    if not args.display:
        args_txt.write_text("+ --no-display\n")
    elif old_args and "--no-display" in old_args.split():
        args_txt.unlink()
    try:
        results = {c: run(c, args) for c in checks}
    finally:
        if old_args is None:
            args_txt.unlink(missing_ok=True)
        else:
            args_txt.write_text(old_args)
    print(" ".join(f"{c}={'ok' if r else 'FAIL'}" for c, r in results.items()))
    return 0 if all(results.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
