"""Ride Jak 1's flut flut and start its boss fights on the Vita runtime in Vita3K.

    mise run vita:mechanics                    # all of them
    mise run vita:mechanics klaww flutflut     # some

Each check boots the runtime in Vita3K (without a display, paced at 60 frames a second, unless
--display), starts play at a continue point (`start`) once the title is up, and gets to the
mechanic through the command channel (`poke`, `call`, `method`), with short pad inputs (`pad`)
only where a player's input is the thing checked. The fights aren't played by pad: the user
decided against scripting boss fights and platforming (they were slow and flaky). Each fight is
started and runs for --seconds with Jak kept from harm, which runs the boss's code on the Vita;
the deterministic replay at finalboss-fight (vita:replay-check) compares a minute of the robot
fight with the desktop frame by frame.

- flutflut (snow-flut-flut): the flut flut waits until beach-flutflut is complete and the yellow
  eco switch (village3-button) is pressed. The check completes the first as a cell pickup does and
  closes the second's first stage (as playing those levels would), puts Jak by the bird, presses
  circle (the game's "press circle to use"), and checks he rides it (target-flut-*), then that the
  stick moves him on it.
- klaww (ogre-start): the fight starts when Jak is within 150 m of Klaww (ogreboss-wait-for-player)
  at the end of a platforming trail, so Jak is put on the middle of the three isles in the lava in
  front of the boss once its intro is over. Passes when Klaww throws his first barrage
  (ogreboss-stage1).
- dark-eco-plant (jungle-tower): the plant sits in a room under the tower that takes blue eco and
  a launcher to reach, so Jak is put there. Passes when it goes for him (plant-boss-attack,
  -spawn or -eat).
- gol-and-maia (finalboss-fight): the robot's blue stage starts with a yellow eco hit and counts
  down hits (hits-to-go, took-hit, set by its event handler when a shot touches its body). Each
  hit is given that way (a stage skipped through the command channel) until the stage ends in its
  dark eco bomb (robotboss-blue-dark-bomb), the first stage change.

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

# fields (all-types.gc's :offset-assert): Jak's root and a root's trans, his fact (fact-info-target
# health) and state-flags (invulnerable: bit 4), the robot's hits-to-go (took-hit follows it)
TARGET_ROOT = 112
TRANS = 16
TARGET_FACT = 144
FACT_HEALTH = 64
TARGET_STATE_FLAGS = 164
INVULNERABLE = 0x10
ROBOT_HITS_TO_GO = 296
# where Jak is put (meters): Klaww's middle isle (40 m up, he falls onto it), the plant's room
KLAWW_ISLE = (208.45, 40.0, -1810.53)
PLANT_ARENA = (274.5, -48.0, -288.1)
# a check's continue point, the boss's process, the states that pass it
BOSSES = {
    "klaww": ("ogre-start", "ogreboss", ("ogreboss-stage1",)),
    "dark-eco-plant": (
        "jungle-tower",
        "plant-boss",
        ("plant-boss-attack", "plant-boss-spawn", "plant-boss-eat"),
    ),
    "gol-and-maia": ("finalboss-fight", "robotboss", ("robotboss-blue-dark-bomb",)),
}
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


def word(p, obj: str, offset: int) -> int | None:
    m = re.search(r"words #x([0-9a-f]+)", p.cmd(f"peek {obj} {offset} 1"))
    return int(m.group(1), 16) if m else None


def teleport(p, x: float, y: float, z: float) -> bool:
    """Puts Jak at x, y, z (meters) by writing his root's trans."""
    root = word(p, "target", TARGET_ROOT)
    if root is None:
        return False
    return p.cmd(
        f"poke #x{root:x} {TRANS} {x * 4096:.1f}f {y * 4096:.1f}f {z * 4096:.1f}f"
    ).startswith("ok")


def keep_safe(p) -> None:
    """Full health and invulnerable, so the fight runs without Jak dying."""
    fact = word(p, "target", TARGET_FACT)
    if fact is not None:
        p.cmd(f"poke #x{fact:x} {FACT_HEALTH} 3.0f")
    flags = word(p, "target", TARGET_STATE_FLAGS)
    if flags is not None and not flags & INVULNERABLE:
        p.cmd(f"poke target {TARGET_STATE_FLAGS} {flags | INVULNERABLE}")


def flutflut(p) -> None:
    if not start_play(p, "snow-flut-flut"):
        return
    bits = struct.unpack("<I", struct.pack("<f", TASK_BEACH_FLUTFLUT))[0]
    p.say("beach-flutflut: " + p.cmd(f"method *game-info* 10 'fuel-cell #x{bits:x} #f"))
    # the bird checks the switch's need-hint stage (flutflut.gc, wait-for-start); Boggy Swamp's
    # bird checks the levitator's
    for task in (TASK_VILLAGE3_BUTTON, TASK_VILLAGE2_LEVITATOR):
        p.say(f"task {task}: " + p.cmd(f"call close-specific-task! {task} {TASK_NEED_HINT}"))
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
    # within 5 m the game says "press circle to use" (flutflut.gc, idle): Jak is put 2 m from it,
    # a little above the ground, and falls
    teleport(p, bird[0] + 2.0, bird[1] + 1.0, bird[2])
    p.wait_frames(60)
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
    start = p.pos()
    p.cmd("pad - 128 0 for 60")
    p.wait_frames(70)
    after = p.pos()
    moved = math.dist((start[0], start[2]), (after[0], after[2])) if start and after else 0.0
    p.say(f"stick forward 60 frames on the flut flut: moved {moved:.1f} m ({after and after[3]})")
    if moved < 2:
        p.fail(f"the flut flut didn't move ({moved:.1f} m)")


def boss(p, check: str, seconds: float) -> None:
    place, name, passing = BOSSES[check]
    if not start_play(p, place):
        return
    keep_safe(p)
    if check == "dark-eco-plant" and not teleport(p, *PLANT_ARENA):
        p.fail("couldn't move Jak")
        return
    states: list[str] = []
    hits = 0
    moved_at = 0.0
    end = time.monotonic() + seconds
    while time.monotonic() < end and p.s.alive():
        keep_safe(p)
        w = p.where(name)
        state = w[3] if w else ""
        if w and (not states or states[-1] != state):
            states.append(state)
            p.say(f"{name}: {state} at {w[0]:.1f} {w[1]:.1f} {w[2]:.1f}; Jak {p.pos()}")
        if state in passing:
            break
        if (
            check == "klaww"
            and state == "ogreboss-wait-for-player"
            and time.monotonic() - moved_at > 15
            and p.level()[1] == "target-stance"
        ):
            # after Klaww's intro, which holds Jak (a teleport during it is undone), and again
            # if the fight hasn't started 15 s after the last
            moved_at = time.monotonic()
            if not teleport(p, *KLAWW_ISLE):
                p.fail("couldn't move Jak")
                return
            p.say(f"Jak put on the middle isle: {p.pos()}")
        if check == "gol-and-maia" and w and "-dark-bomb" not in state:
            # the stage's hits, as robotboss-handler lands one: hits-to-go to zero, took-hit set
            left = word(p, name, ROBOT_HITS_TO_GO) or 0
            if 0 < left < 0x80000000:
                p.cmd(f"poke {name} {ROBOT_HITS_TO_GO} 0 #t")
                hits += 1
        time.sleep(0.5)
    p.shot(name)
    p.say(
        f"{name}: states {' '.join(states) or '-'}"
        + (f"; hits given {hits}" if hits else "")
        + f"; Jak: {p.level()[1]}"
    )
    if not any(st in passing for st in states):
        p.fail(f"{name} never reached {' or '.join(passing)} in {seconds:.0f} s")


def run(check: str, args) -> bool:
    out = OUT / check
    with vita_session.Session(out / "vita3k", timeout=args.timeout, screenshots=True) as s:
        p = play_mod.Play(s)
        try:
            if check == "flutflut":
                flutflut(p)
            else:
                boss(p, check, args.seconds)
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
    ap.add_argument("checks", nargs="*", help=f"some of {', '.join(CHECKS)} (default: all)")
    ap.add_argument(
        "--seconds", type=float, default=90, help="real seconds a fight may take to get there"
    )
    ap.add_argument("--timeout", type=int, default=600, help="seconds Vita3K may run per check")
    ap.add_argument("--display", action="store_true", help="with the display (default: without)")
    args = ap.parse_args()
    checks = args.checks or CHECKS
    unknown = [c for c in checks if c not in CHECKS]
    if unknown:
        sys.exit(f"unknown checks: {unknown}")
    args_txt = vita_session.data_dir() / "args.txt"
    old_args = args_txt.read_text() if args_txt.exists() else None
    if not args.display:
        # paced at 60 frames a second, as with the display: without it the game runs as fast as
        # Vita3K goes (several hundred frames a second), and the steps here are in real time
        args_txt.write_text("+ --no-display --headless-fps 60\n")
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
