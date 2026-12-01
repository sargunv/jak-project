"""Ride Jak 1's flut flut and start its boss fights on the Vita runtime in Vita3K.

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
- klaww (ogre-start): the fight starts when Jak is within 150 m of Klaww (ogreboss-wait-for-player)
  at the end of a platforming trail, so Jak is put on the ledge in front of the boss (`poke` on his
  root's position). The check passes when Klaww starts stage 1 (boulders); then the bridge is
  marked assembled, which stage 2 waits for along with Jak, and what follows is reported.
- dark-eco-plant (jungle-tower): the plant sits in a room under the tower that takes blue eco and
  a launcher to reach, so Jak is put there. It lunges at him (a bite eats him: he's made
  invulnerable and his health kept full), spawns aphids, and lowers its head once they're dead.
  Jak kills the aphids by pad (steered to each with `walk`, then a spin); the check passes when
  the plant lowers its head (plant-boss-vulnerable), the moment Jak would bounce off its leaves
  onto it.
- gol-and-maia (finalboss-fight): the robot counts down yellow eco hits in each stage (took-hit,
  set by its event handler when a shot touches it). Each stage's last hit is given that way, so
  the blue stage runs as in the fight and ends in a dark eco bomb. Jak escapes it by pad: blue
  eco from the vent that opens on the arena's ring, round the ring to the launcher, a jump on it,
  and the launch carries him over the blast. The check passes when the green stage starts (its
  green eco lurkers, which end it, aren't fought yet).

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
import training_course  # noqa: E402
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
# eco (robotboss.gc, robotboss-blue-wait), the dark eco plant (plant-boss.gc) until he's within 60
# m of it, in its room under jungleb's only continue point.
BOSSES = {
    "klaww": ("ogre-start", "ogreboss"),
    "dark-eco-plant": ("jungle-tower", "plant-boss"),
    "gol-and-maia": ("finalboss-fight", "robotboss"),
}
# fields (all-types.gc's :offset-assert): Klaww's far-pos, near-pos, z-plane and bridge-assembled,
# the robot's took-hit, Jak's root and a root's trans
KLAWW_FAR_POS = 272
KLAWW_NEAR_POS = 288
KLAWW_Z_PLANE = 256
KLAWW_BRIDGE_ASSEMBLED = 428
ROBOT_HITS_TO_GO = 296  # took-hit follows it, at 300
# the plant's health and aphid-count, Jak's fact (fact-info-target health) and state-flags
# (invulnerable: bit 4)
PLANT_HEALTH = 196
PLANT_APHIDS = 252
TARGET_FACT = 144
FACT_HEALTH = 64
TARGET_STATE_FLAGS = 164
INVULNERABLE = 0x10
# where the plant's intro films Jak (its movie-pos), in its room under the tower
PLANT_ARENA = (274.5, -48.0, -288.1)
TARGET_ROOT = 112
TRANS = 16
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
        p.say(f"stick forward 60 frames on the flut flut: moved {moved:.1f} m ({after[3]})")


def peek_floats(p, obj: str, offset: int, n: int = 3) -> list[float] | None:
    m = re.search(r"floats((?: \S+){" + str(n) + "})", p.cmd(f"peek {obj} {offset} {n}"))
    return [float(v) for v in m.group(1).split()] if m else None


def teleport(p, x: float, y: float, z: float) -> bool:
    """Puts Jak at x, y, z (game units) by writing his root's trans (peek/poke)."""
    m = re.search(r"words #x([0-9a-f]+)", p.cmd(f"peek target {TARGET_ROOT} 1"))
    if not m:
        return False
    root = int(m.group(1), 16)
    return p.cmd(f"poke #x{root:x} {TRANS} {x:.1f}f {y:.1f}f {z:.1f}f").startswith("ok")


def klaww(p, seconds: float, states: list[str]) -> None:
    """The fight starts when Jak is within 150 m of Klaww's far-pos (ogreboss-wait-for-player);
    the trail up to it is a platforming section, so Jak is put on the ledge in front of the boss
    (near-pos, moved toward Jak along z-plane). Stage 1 throws boulders; stage 2 comes once the
    bridge is assembled (blue eco boulders, here the field set) and Jak is close."""
    # after its intro (which holds Jak, target-grab)
    end = time.monotonic() + 60
    while time.monotonic() < end and p.s.alive():
        w = p.where("ogreboss")
        if w and w[3] == "ogreboss-wait-for-player" and p.level()[1] == "target-stance":
            break
        time.sleep(1)
    far = peek_floats(p, "ogreboss", KLAWW_FAR_POS)
    near = peek_floats(p, "ogreboss", KLAWW_NEAR_POS)
    zplane = peek_floats(p, "ogreboss", KLAWW_Z_PLANE)
    if not (far and near and zplane):
        p.fail("can't read Klaww's positions")
        return
    p.say(
        "Klaww far-pos {:.1f} {:.1f} {:.1f}, near-pos {:.1f} {:.1f} {:.1f}".format(
            *[v / 4096 for v in far + near]
        )
    )
    # Jak's side of the lava is somewhere between the start and 150 m from far-pos, along
    # z-plane; spots are tried from the far end until he lands without dying
    placed = False
    for metres in (148, 140, 130, 120, 110, 100):
        spot = [far[i] + zplane[i] * metres * 4096 for i in range(3)]
        spot[1] = far[1] + 30 * 4096
        if not teleport(p, *spot):
            p.fail("couldn't move Jak")
            return
        p.wait_frames(120)
        pos = p.pos()
        p.say(f"Jak put {metres} m from far-pos: {pos}")
        near_spot = pos and math.dist((pos[0], pos[2]), (spot[0] / 4096, spot[2] / 4096)) < 15
        if near_spot and pos[3].startswith("target-") and "death" not in pos[3]:
            placed = True
            break
        p.wait_frames(300)  # back at the continue point
    if not placed:
        p.fail("no spot found for Jak in front of Klaww")
        return
    watch(p, "ogreboss", seconds / 2, states)
    p.say("bridge assembled: " + p.cmd(f"poke ogreboss {KLAWW_BRIDGE_ASSEMBLED} #t"))
    watch(p, "ogreboss", seconds / 2, states)
    for stage in ("ogreboss-stage1",):
        if stage not in states:
            p.fail(f"Klaww never reached {stage}")


# the final boss's arena: the robot hovers over a dark eco pool in the middle of a ring; during
# a dark eco bomb a blue eco vent opens on the ring's south side, and its launcher is on the north
ROBOT_CENTER = (3022.4, -4851.1)
ROBOT_RING = 21.0
ROBOT_VENT = (3022.4, -4871.2)
ROBOT_LAUNCHER = (3022.4, -4831.0)
# the robot's stages the check reaches: the blue one's hits are given, its dark eco bomb escaped
# on the launcher, and the green one starts. That one ends when its green eco lurkers are dead,
# which isn't scripted yet (Jak's spins at them didn't kill any), so the red and yellow ones aren't
# reached.
ROBOT_STAGES = ["robotboss-blue", "robotboss-green"]
ROBOT_UNTIL = "robotboss-green-wait"


def ring_walk(p, to_angle: float) -> None:
    """Walks Jak around the arena's ring (the pool in the middle is dark eco) to an angle, the
    short way."""
    q = p.pos()
    if not q:
        return
    a = math.atan2(q[2] - ROBOT_CENTER[1], q[0] - ROBOT_CENTER[0])
    d = (to_angle - a + math.pi) % (2 * math.pi) - math.pi
    n = max(1, int(abs(d) / (math.pi / 6)))
    for k in range(1, n + 1):
        t = a + d * k / n
        x = ROBOT_CENTER[0] + ROBOT_RING * math.cos(t)
        z = ROBOT_CENTER[1] + ROBOT_RING * math.sin(t)
        training_course.walk(p, x, z, 1.6, timeout=8)


def escape_bomb(p) -> bool:
    """A dark eco bomb: Jak takes blue eco at the vent that opens for it, runs round the ring to
    the launcher and jumps on it; the launch carries him over the blast (robotboss-*-dark-bomb-wait
    moves on once the bomb is gone and Jak isn't in a launch jump)."""
    ring_walk(p, -math.pi / 2)
    end = time.monotonic() + 20
    while time.monotonic() < end and p.s.alive() and training_course.blue_eco(p) <= 0:
        training_course.walk(p, *ROBOT_VENT, 0.5, timeout=2)
        time.sleep(0.2)
    if training_course.blue_eco(p) <= 0:
        p.say(f"no blue eco at the vent: {p.pos()}")
        return False
    ring_walk(p, math.pi / 2)
    training_course.walk(p, *ROBOT_LAUNCHER, 0.5, timeout=8)
    p.cmd("track 120")
    p.press("x", frames=10, wait=60)
    launched = "target-launch" in p.cmd("tracked")
    p.say(f"launcher: {'launched' if launched else 'not launched'}, {p.pos()}")
    return launched


def gol_and_maia(p, seconds: float, states: list[str]) -> None:
    """The robot takes yellow eco hits in each of its stages: robotboss-handler counts hits-to-go
    down and sets took-hit when a shot touches it, and the stage moves on at zero. Each stage's
    last hit is given that way, so the stages, their attacks and the movies between them run as
    in a fight. Each stage then ends in a dark eco bomb, which Jak escapes by pad on the launcher
    (escape_bomb) for the next stage to start. Jak's health is kept full and he's invulnerable
    between the bombs (the robot's shots), not during one, which then never goes off. The check
    passes when the green stage starts (ROBOT_STAGES).
    """
    fact = word(p, "target", TARGET_FACT)
    end = time.monotonic() + seconds
    hits = 0
    escaped = []
    bomb = False  # this bomb was tried
    while time.monotonic() < end and p.s.alive():
        if fact:
            p.cmd(f"poke #x{fact:x} {FACT_HEALTH} 3.0f")
        w = p.where("robotboss")
        state = w[3] if w else ""
        if w and (not states or states[-1] != state):
            states.append(state)
            q = p.pos()
            p.say(f"robotboss: {state} at {w[0]:.1f} {w[1]:.1f} {w[2]:.1f}; Jak {q}")
        if state == ROBOT_UNTIL:
            break
        # kept from harm between the bombs (the green stage's shots and lurkers kill him where
        # he lands), but not during one: invulnerable, the bomb never goes off
        flags = word(p, "target", TARGET_STATE_FLAGS)
        if flags is not None:
            want = flags & ~INVULNERABLE if "-dark-bomb" in state else flags | INVULNERABLE
            if want != flags:
                p.cmd(f"poke target {TARGET_STATE_FLAGS} {want}")
        if "-dark-bomb" not in state:
            bomb = False
        elif not bomb:
            bomb = True
            if escape_bomb(p):
                escaped.append(state.split("-dark-bomb")[0])
            continue
        # the stage's last hit, as robotboss-handler lands one: hits-to-go to zero, took-hit set
        # (one at a time, the dark eco bombs came between and the stage started its count over)
        m = re.search(r"words #x([0-9a-f]+)", p.cmd(f"peek robotboss {ROBOT_HITS_TO_GO} 1"))
        left = int(m.group(1), 16) if m else 0
        if "-dark-bomb" not in state and 0 < left < 0x80000000:
            p.cmd(f"poke robotboss {ROBOT_HITS_TO_GO} 0 #t")
            hits += 1
        time.sleep(0.5)
    p.say(f"hits given: {hits}, bombs escaped: {', '.join(escaped) or 'none'}")
    for stage in ROBOT_STAGES:
        if not any(s == stage or s.startswith(stage + "-") for s in states):
            p.fail(f"the robot never reached {stage}")


def word(p, obj: str, offset: int) -> int | None:
    m = re.search(r"words #x([0-9a-f]+)", p.cmd(f"peek {obj} {offset} 1"))
    return int(m.group(1), 16) if m else None


def dark_eco_plant(p, seconds: float, states: list[str]) -> None:
    """The plant (plant-boss) lunges at Jak and spawns aphids; once they're dead it lowers its
    head (plant-boss-vulnerable) for Jak to hit from its leaves. Jak is put in its room (the way
    down the tower takes blue eco and a launcher), kept from harm (invulnerable, full health: a
    lunge eats him) except while the plant idles, which it leaves only for a Jak it can hurt, and
    kills the aphids by pad: steered to each, spin. The check passes when the plant lowers its
    head."""
    fact = word(p, "target", TARGET_FACT)
    flags = word(p, "target", TARGET_STATE_FLAGS)
    if fact is None or flags is None:
        p.fail("can't read Jak's fields")
        return
    p.cmd(f"poke target {TARGET_STATE_FLAGS} {flags | INVULNERABLE}")
    if not teleport(p, *(v * 4096 for v in PLANT_ARENA)):
        p.fail("couldn't move Jak")
        return
    end = time.monotonic() + seconds
    kills = 0
    while time.monotonic() < end and p.s.alive():
        p.cmd(f"poke #x{fact:x} {FACT_HEALTH} 3.0f")
        w = p.where("plant-boss")
        if w and (not states or states[-1] != w[3]):
            states.append(w[3])
            p.say(f"plant-boss: {w[3]}")
        if w and w[3] == "plant-boss-vulnerable":
            p.shot("plant-boss-vulnerable")
            break
        # plant-boss-idle attacks (and so spawns aphids again) only when Jak isn't invulnerable:
        # made so the whole time, a plant that went idle with aphids left stayed idle (1 run of
        # 2). So he's vulnerable while it idles, invulnerable again once it lunges
        cur = word(p, "target", TARGET_STATE_FLAGS)
        if w and cur is not None:
            want = cur & ~INVULNERABLE if w[3] == "plant-boss-idle" else cur | INVULNERABLE
            if want != cur:
                p.cmd(f"poke target {TARGET_STATE_FLAGS} {want}")
        a = p.where("aphid")
        if a:
            training_course.walk(p, a[0], a[2], 1.5, timeout=4)
            p.press("circle", frames=4, wait=25)
            if not p.where("aphid"):
                kills += 1
                p.say(f"aphid killed ({kills})")
        else:
            time.sleep(0.5)
    p.say(f"aphids killed: {kills}, health {peek_floats(p, 'plant-boss', PLANT_HEALTH, 1)}")
    if "plant-boss-vulnerable" not in states:
        p.fail("the plant never lowered its head")


def watch(p, name: str, seconds: float, states: list[str]) -> int:
    end = time.monotonic() + seconds
    seen = 0
    while time.monotonic() < end and p.s.alive():
        w = p.where(name)
        if w:
            seen += 1
            if not states or states[-1] != w[3]:
                states.append(w[3])
                p.say(f"{name}: {w[3]} at {w[0]:.1f} {w[1]:.1f} {w[2]:.1f}")
        time.sleep(1)
    return seen


def boss(p, place: str, name: str, seconds: float) -> None:
    if not start_play(p, place):
        return
    states: list[str] = []
    # the plant is spawned once Jak is in its room
    if name != "plant-boss" and not watch(p, name, 5, states):
        p.fail(f"no {name} process at {place}")
        return
    if name == "ogreboss":
        klaww(p, seconds, states)
    elif name == "plant-boss":
        dark_eco_plant(p, seconds, states)
    else:
        gol_and_maia(p, max(seconds, 120), states)
    p.shot(name)
    p.say(f"{name}: states {' '.join(states) or '-'}; Jak: {p.level()[1]}")


def run(check: str, args) -> bool:
    out = OUT / check
    with vita_session.Session(out / "vita3k", timeout=args.timeout, screenshots=True) as s:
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
    ap.add_argument("checks", nargs="*", help=f"some of {', '.join(CHECKS)} (default: all)")
    ap.add_argument("--seconds", type=float, default=60, help="real seconds a boss fight runs")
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
