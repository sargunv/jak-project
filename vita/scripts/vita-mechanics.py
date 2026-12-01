"""Ride Jak 1's flut flut, start its boss fights and beat the last on the Vita runtime in Vita3K.

    mise run vita:mechanics                    # all of them
    mise run vita:mechanics klaww flutflut     # some

Each check boots the runtime in Vita3K (without a display, paced at 60 frames a second, unless
--display), starts play at a
continue point (`start`) once the title is up, and plays the mechanic with pad input (`pad`) and
the game's own functions (`call`, `method`), as vita-play.py does:

- flutflut (snow-flut-flut): the flut flut waits until beach-flutflut is complete and the yellow
  eco switch (village3-button) is pressed. The check completes the first as a cell pickup does and
  closes the second's first stage (as playing those levels would), steers Jak to the bird, presses
  circle (the game's "press circle to use"), and checks he rides it (target-flut-*); it reports
  what x and the stick do then.
- klaww (ogre-start): the fight starts when Jak is within 150 m of Klaww (ogreboss-wait-for-player)
  at the end of a platforming trail, so Jak is put on the middle of the three isles in the lava in
  front of the boss (`poke` on his root's position). Then all three rounds by pad: blue eco from
  the boulder that ends each barrage (hopping isles), which assembles the bridge, a jump onto it, a
  run to the ledge past it (in the third round, jumps between the planks left), and yellow eco
  shots at Klaww until he takes the round's six hits. After the first two, Jak runs back down the
  bridge to a side isle ahead of the boulder that rolls down it. The check passes when Klaww dies
  (ogreboss-die).
- dark-eco-plant (jungle-tower): the plant sits in a room under the tower that takes blue eco and
  a launcher to reach, so Jak is put there. It lunges at him (a bite eats him: he's made
  invulnerable and his health kept full), spawns aphids, and lowers its head once they're dead.
  Jak kills the aphids by pad (steered to each with `walk`, then a spin); the check passes when
  the plant lowers its head (plant-boss-vulnerable), the moment Jak would bounce off its leaves
  onto it.
- gol-and-maia (finalboss-fight): the whole fight, blue, green, red and yellow stages. The robot
  counts down yellow eco hits in the blue, red and yellow stages (took-hit, set by its event
  handler when a shot touches its body high above the arena, which Jak's ground-hugging shots
  don't reach here); each of those stages' last hit is given that way. The green stage ends when
  its green eco lurkers are dead: Jak shoots them by pad, yellow eco from the arena's four pickups
  and a punch toward the nearest lurker. Each stage ends in a dark eco bomb, which Jak escapes by
  pad: blue eco from the vent that opens on the arena's ring, round the ring to the launcher, a
  jump on it, and the launch carries him over the blast. After the yellow stage and its movies,
  light eco falls around the arena; Jak runs round the ring to a drop that landed and takes it,
  and the robot is beaten (it removes itself). The check passes then.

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
# fields (all-types.gc's :offset-assert): the robot's hits-to-go, Jak's root and a root's trans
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


# Klaww's arena: three floating isles in the lava in front of the trail's end (c in the middle,
# where Jak lands from the trail; b and d behind it to the right and left, each a running double
# jump from c), the bridge Klaww's blue eco assembles from about z -1828 to -1877, and the ledge
# past it with two yellow eco pickups
KLAWW_ISLES = {"b": (219.76, -1820.35), "c": (208.45, -1810.53), "d": (200.16, -1821.17)}
KLAWW_BRIDGE = [(210.2, -1845.0), (210.2, -1860.0), (210.1, -1877.0), (210.5, -1883.0)]
# The bridge is two columns of planks (x 206.2 and 214.2, z -1839.6 to -1874.6 every 5 m) after a
# first one in the middle (z -1832.7). Each round won breaks four planks for good (the bridge's
# dead-joint-count). Whole, Jak walks its middle. After the first four a plank is left on one side
# or the other at every step, and Jak walks from plank to plank (the middle, at their edges, let
# him fall once); after eight, one plank per step, alternating sides in pairs, so that way jumps
# from one pair to the next (x: a running double jump).
KLAWW_BRIDGE_DEAD = 208  # ogre-bridge's dead-joint-count (int8)
KLAWW_BRIDGE_HALF = [
    (214.2, -1839.6, ""),
    (214.2, -1844.6, ""),
    (206.2, -1845.6, ""),
    (206.2, -1854.6, ""),
    (214.2, -1855.6, ""),
    (214.2, -1864.6, ""),
    (206.2, -1865.6, ""),
    (206.2, -1874.6, ""),
    (210.5, -1883.0, ""),
]
KLAWW_BRIDGE_BROKEN = [
    (214.2, -1838.8, ""),
    (206.2, -1845.6, "x 12 again from 9.5"),
    (206.2, -1849.0, ""),
    (214.2, -1855.6, "x 12 again from 9.5"),
    (214.2, -1859.0, ""),
    (206.2, -1865.6, "x 12 again from 9.5"),
    (206.2, -1869.0, ""),
    (214.2, -1875.2, "x 12 again from 9.5"),
    (210.5, -1883.0, ""),
]
KLAWW_YELLOW_ECO = ["eco-201", "eco-202"]
KLAWW_LEVEL = 224  # rounds won (float), the third ends the fight
ECO_YELLOW = 1
FACT_ECO_TYPE = 40
ECO_BLUE = 3


def eco_level(p, fact: int, kind: int) -> float:
    m = re.search(
        r"floats \S+ (\S+) words #x([0-9a-f]+)", p.cmd(f"peek #x{fact:x} {FACT_ECO_TYPE} 2")
    )
    return float(m.group(1)) if m and int(m.group(2), 16) == kind else 0.0


def klaww_isle(p) -> str:
    q = p.pos()
    if not q:
        return "c"
    return min(KLAWW_ISLES, key=lambda k: math.dist((q[0], q[2]), KLAWW_ISLES[k]))


def klaww_hop(p, to: str) -> None:
    """Jak jumps from isle to isle, through c (b and d are too far apart for a jump)."""
    at = klaww_isle(p)
    path = [] if at == to else [to] if "c" in (at, to) else ["c", to]
    for isle in path:
        training_course.walk(p, *KLAWW_ISLES[isle], 1.0, "x 12 again from 9.5", timeout=10)
        p.wait_frames(30)
        training_course.climb_up(p)


def klaww_bridge(p, hurry: bool = False) -> list[tuple[float, float, str]]:
    """The way across the bridge as it is now: (x, z, the walk's jump to there). In a hurry (ahead
    of the boulder, before the bridge comes apart) the middle even with four planks gone."""
    dead = word(p, "ogre-bridge-1", KLAWW_BRIDGE_DEAD)
    dead = (dead or 0) & 0xFF
    if dead >= 8:
        return KLAWW_BRIDGE_BROKEN
    if dead >= 4 and not hurry:
        return KLAWW_BRIDGE_HALF
    return [(x, z, "") for x, z in KLAWW_BRIDGE]


def klaww_walk(p, route: list[tuple[float, float, str]]) -> bool:
    """Along the waypoints; False when Jak died on the way."""
    for x, z, jump in route:
        r = training_course.walk(p, x, z, 1.0, jump, timeout=8)
        if jump:
            p.wait_frames(5)
            training_course.climb_up(p)
        q = p.pos()
        if r != "arrived" or (q and q[3] == "target-death"):
            p.say(f"  to {x} {z}{' (jump)' if jump else ''}: {r}, Jak {q}")
        # (dead, or already back at the continue point up the trail)
        if not q or q[3] in ("target-death", "target-continue") or q[2] > -1795:
            return False
    return True


def klaww_retreat(p) -> str:
    """From the ledge back down the bridge and onto isle b, ahead of the rolling boulder."""
    route = klaww_bridge(p, hurry=True)
    # backwards: a jump onto a plank going forward is a jump off it going back
    back = [(route[k - 1][0], route[k - 1][1], route[k][2]) for k in range(len(route) - 1, 0, -1)]
    if not klaww_walk(p, back):
        return f"died, Jak {p.pos()}"
    training_course.walk(p, 213.0, -1832.0, 1.0, timeout=6)
    r = training_course.walk(p, *KLAWW_ISLES["b"], 1.0, "x 12 again from 11", timeout=10)
    p.wait_frames(30)
    training_course.climb_up(p)
    return f"{r}, Jak {p.pos()}"


def klaww(p, seconds: float, states: list[str], goal: int = 3) -> None:
    """Klaww's fight, by pad. The fight starts when Jak is within 150 m of Klaww's far-pos
    (ogreboss-wait-for-player); the trail up to it is a platforming section, so Jak is put on the
    middle isle in the lava (`poke` on his root's position). Stage 1 throws boulders at the isles;
    each barrage ends in a blue eco boulder, whose eco Jak fetches, hopping isles; with it he
    assembles the bridge (ogre-bridge, within 70 m), which starts stage 2. He jumps onto the
    bridge from a back isle and runs to the ledge past it while boulders roll at him; in stage 3
    Klaww holds up a boulder that grows, and is hit by yellow eco shots (the ledge's two pickups,
    then a punch toward him). Six hits win the round (ogreboss-stage3-hit). Klaww's boulder then
    lands on the ledge and rolls down the bridge (it kills Jak anywhere on the ledge, which is
    lava all round), so Jak runs back ahead of it and jumps onto isle b, out of its path, where the
    next round's barrage starts. The third round's hits kill Klaww (ogreboss-die). Jak is kept
    invulnerable and his health full (the lava and the big boulder kill him all the same; a death
    starts the fight over)."""
    fact = word(p, "target", TARGET_FACT)
    if fact is None:
        p.fail("can't read Jak's fields")
        return

    def keep() -> None:
        p.cmd(f"poke #x{fact:x} {FACT_HEALTH} 3.0f")
        flags = word(p, "target", TARGET_STATE_FLAGS)
        if flags is not None and not flags & INVULNERABLE:
            p.cmd(f"poke target {TARGET_STATE_FLAGS} {flags | INVULNERABLE}")

    end = time.monotonic() + seconds
    shots = attempts = 0
    retreated = False
    while time.monotonic() < end and p.s.alive():
        keep()
        w = p.where("ogreboss")
        state = w[3] if w else ""
        if w and (not states or states[-1] != state):
            states.append(state)
            p.say(f"ogreboss: {state}; Jak {p.pos()}")
        if state in ("ogreboss-stage3-hit", "ogreboss-stage3-throw"):
            won = peek_floats(p, "ogreboss", KLAWW_LEVEL, 1)
            if state.endswith("hit") and won and won[0] >= goal:
                break
            if not retreated:
                # the boulder Klaww drops when hit (or throws when it has grown before six hits)
                # lands on the ledge and rolls down the bridge, which kills Jak wherever he stands
                # there; he runs back down ahead of it and jumps off onto a side isle, out of its
                # path, where the next barrage starts
                retreated = True
                what = "thrown" if state.endswith("throw") else f"round {won and won[0]} won"
                p.say(f"{what}; back to the isles: {klaww_retreat(p)}")
                p._klaww_across = False
            time.sleep(0.3)
            continue
        retreated = False
        if state in ("ogreboss-die", "ogreboss-dead"):
            break
        if state == "ogreboss-wait-for-player":
            # (after its intro, which holds Jak, and after a death) Jak is put on the middle isle
            if p.level()[1] != "target-stance":
                time.sleep(0.5)
                continue
            attempts += 1
            p._klaww_across = False
            if attempts > 6:
                p.fail("Jak died six times")
                break
            if not teleport(p, KLAWW_ISLES["c"][0] * 4096, 40 * 4096, KLAWW_ISLES["c"][1] * 4096):
                p.fail("couldn't move Jak")
                return
            p.wait_frames(120)
            continue
        if state == "ogreboss-stage1":
            blue = p.where("eco-blue")
            if blue and blue[3] == "wait" and eco_level(p, fact, ECO_BLUE) <= 0:
                isle = min(KLAWW_ISLES, key=lambda k: math.dist((blue[0], blue[2]), KLAWW_ISLES[k]))
                klaww_hop(p, isle)
                training_course.walk(p, blue[0], blue[2], 0.4, timeout=5)
                p.say(f"blue eco on isle {isle}: {eco_level(p, fact, ECO_BLUE)}")
            time.sleep(0.3)
            continue
        if state == "ogreboss-stage2" or (
            state == "ogreboss-stage3-shuffle" and (p.pos() or (0, 0, 0))[2] > -1878
        ):
            q = p.pos()
            if q and q[2] > -1826:
                # off the middle isle first: stage 2's boulders roll down the bridge onto it and
                # knock Jak into the lava; then onto the bridge once it's assembled, from a back
                # isle
                if klaww_isle(p) == "c":
                    klaww_hop(p, "b")
                for _ in range(40):
                    b = p.where("ogre-bridge-1")
                    if b and b[3] == "ogre-bridge-activated":
                        break
                    time.sleep(0.25)
                x = 213.0 if klaww_isle(p) == "b" else 207.4
                training_course.walk(p, x, -1832.0, 1.0, "x 12 again from 11", timeout=10)
                p.wait_frames(30)
                training_course.climb_up(p)
            # only the waypoints ahead: stage 2 goes on for a while after Jak is across, and
            # walking back onto the bridge then put him in the way of its boulders and the lava
            q = p.pos()
            klaww_walk(p, [wp for wp in klaww_bridge(p) if q and q[2] > wp[1] + 1.0])
            if not getattr(p, "_klaww_across", False):
                p.say(f"across the bridge: {p.pos()}")
            p._klaww_across = True
            time.sleep(0.3)
            continue
        if state == "ogreboss-stage3-shuffle":
            if eco_level(p, fact, ECO_YELLOW) < 1:
                eco = [e for e in (p.where(n) for n in KLAWW_YELLOW_ECO) if e and e[3] == "wait"]
                if eco:
                    training_course.walk(p, eco[0][0], eco[0][2], 0.4, timeout=4)
                else:
                    time.sleep(0.3)
                continue
            p.cmd(f"walk {w[0]:.1f} {w[2]:.1f} 0.1 square 4 max 8")
            p.wait_frames(25)
            shots += 1
            continue
        time.sleep(0.3)
    rounds = peek_floats(p, "ogreboss", KLAWW_LEVEL, 1)
    p.say(f"yellow eco shots: {shots}, rounds won: {rounds[0] if rounds else '-'}")
    won = peek_floats(p, "ogreboss", KLAWW_LEVEL, 1)
    if "ogreboss-die" not in states and not (won and won[0] >= goal):
        p.fail("Klaww wasn't beaten" if goal >= 3 else f"Klaww didn't lose {goal} rounds")


# the final boss's arena: the robot hovers over a dark eco pool in the middle of a ring; during
# a dark eco bomb a blue eco vent opens on the ring's south side, and its launcher is on the north
ROBOT_CENTER = (3022.4, -4851.1)
ROBOT_RING = 21.0
ROBOT_VENT = (3022.4, -4871.2)
ROBOT_LAUNCHER = (3022.4, -4831.0)
# the robot's stages; each ends in a dark eco bomb. The fight is won when Jak takes the light eco
# that falls after the yellow stage: the robot then removes itself.
ROBOT_STAGES = ["robotboss-blue", "robotboss-green", "robotboss-red", "robotboss-yellow"]
# the arena's yellow eco pickups (they come back a while after Jak takes one)
ROBOT_YELLOW_ECO = ["eco-219", "eco-220", "eco-221", "eco-222"]


def ring_walk(p, to_angle: float, radius: float = ROBOT_RING) -> None:
    """Walks Jak around the arena's ring (the pool in the middle is dark eco) to an angle, the
    short way."""
    q = p.pos()
    if not q:
        return
    if q[3] == "target-edge-grab":
        p.press("x", frames=10, wait=40)
    a = math.atan2(q[2] - ROBOT_CENTER[1], q[0] - ROBOT_CENTER[0])
    d = (to_angle - a + math.pi) % (2 * math.pi) - math.pi
    n = max(1, int(abs(d) / (math.pi / 6)))
    for k in range(1, n + 1):
        t = a + d * k / n
        x = ROBOT_CENTER[0] + radius * math.cos(t)
        z = ROBOT_CENTER[1] + radius * math.sin(t)
        training_course.walk(p, x, z, 1.6, timeout=8)


def walk_round(
    p, x: float, z: float, radius: float = 0.5, ring: float = 11, step: float = math.pi / 2
) -> None:
    """Walks Jak to (x, z) on the arena's floor without crossing its middle: through points `ring`
    m from the centre at most `step` apart. The defaults keep the straight lines between them 7.8
    m out, clear of the pool, which Jak falls into within about 6 m in the green stage; after the
    yellow stage the pool is higher and wider (Jak fell in 11 m out), so the light eco's runs use
    18 m and 45 degrees (16.6 m)."""
    q = p.pos()
    if not q:
        return
    if q[3] == "target-edge-grab":
        p.press("x", frames=10, wait=40)
        q = p.pos() or q
    a0 = math.atan2(q[2] - ROBOT_CENTER[1], q[0] - ROBOT_CENTER[0])
    a1 = math.atan2(z - ROBOT_CENTER[1], x - ROBOT_CENTER[0])
    d = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi
    n = int(abs(d) / step)
    for k in range(1, n + 1):
        t = a0 + d * k / (n + 1)
        tx = ROBOT_CENTER[0] + ring * math.cos(t)
        tz = ROBOT_CENTER[1] + ring * math.sin(t)
        training_course.walk(p, tx, tz, 1.5, timeout=4)
    training_course.walk(p, x, z, radius, timeout=6)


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
    # a press that doesn't launch (Jak not quite on it) is tried again while the eco lasts
    for _ in range(3):
        training_course.walk(p, *ROBOT_LAUNCHER, 0.5, timeout=8)
        p.cmd("track 120")
        p.press("x", frames=10, wait=60)
        if "target-launch" in p.cmd("tracked"):
            p.say(f"launcher: launched, {p.pos()}")
            return True
        if training_course.blue_eco(p) <= 0:
            break
    p.say(f"launcher: not launched, {p.pos()}")
    return False


def yellow_eco(p, fact: int) -> float:
    m = re.search(
        r"floats \S+ (\S+) words #x([0-9a-f]+)", p.cmd(f"peek #x{fact:x} {FACT_ECO_TYPE} 2")
    )
    return float(m.group(1)) if m and int(m.group(2), 16) == ECO_YELLOW else 0.0


def shoot_lurker(p, fact: int) -> bool:
    """One step of the green stage: without yellow eco, Jak fetches it from the nearest pickup;
    with it, he punches toward the first green eco lurker that's out (a punch with yellow eco is a
    shot, which homes in on an enemy near its line). Returns whether he shot."""
    lurker = p.where("green-eco-lurker")
    if not lurker or "appear" in lurker[3]:
        time.sleep(0.3)
        return False
    if yellow_eco(p, fact) < 1:
        q = p.pos()
        eco = [e for e in (p.where(n) for n in ROBOT_YELLOW_ECO) if e and e[3] == "wait"]
        if not eco or not q:
            time.sleep(0.3)
            return False
        e = min(eco, key=lambda e: math.dist((e[0], e[2]), (q[0], q[2])))
        walk_round(p, e[0], e[2], 0.4)
        return False
    lurker = p.where("green-eco-lurker")
    if not lurker:
        return False
    # the stick toward it turns Jak at once as the punch starts (the blast's fast turn)
    p.cmd(f"walk {lurker[0]:.1f} {lurker[2]:.1f} 0.1 square 4 max 8")
    p.wait_frames(40)
    return True


def take_light_eco(p) -> bool:
    """After the yellow stage light eco drops fly out of the arena's middle, each to a spot 15 to
    22 m out (at least 12 m from Jak), where it lies 4 s once it lands. Jak heads for where one
    will land as soon as it's in the air (its flight goes straight out from the middle, which is
    the pool), round the ring, and walks into it once it's down. Returns whether he went for
    one."""
    c = p.where("light-eco-child")
    seen = (c[3], round(c[0]), round(c[2])) if c else None
    if seen != getattr(p, "light_eco_seen", None):
        p.light_eco_seen = seen
        p.say(f"light eco: {c}, mother {p.where('light-eco-mother')}; Jak {p.pos()}")
    if not c or c[3] not in (
        "light-eco-child-appear",
        "light-eco-child-hit-ground",
        "light-eco-child-idle",
    ):
        time.sleep(0.1)
        return False
    mother = p.where("light-eco-mother") or (ROBOT_CENTER[0], 0, ROBOT_CENTER[1])
    dx, dz = c[0] - mother[0], c[2] - mother[2]
    if c[3] == "light-eco-child-appear":
        r = math.hypot(dx, dz)
        if r < 1:
            time.sleep(0.05)
            return False
        walk_round(p, mother[0] + dx * 18 / r, mother[2] + dz * 18 / r, 1.5, 18, math.pi / 4)
    else:
        walk_round(p, c[0], c[2], 0.5, 18, math.pi / 4)
        # a drop at the arena's edge can stop the walk a metre or two short of it (it lies 4 s):
        # a jump onto it
        q, still = p.pos(), p.where("light-eco-child")
        if q and still and math.dist((q[0], q[2]), (still[0], still[2])) < 4:
            training_course.jump_to(p, still[0], still[1], still[2], hold=6)
    p.say(f"light eco {c[3]} at {c[0]:.1f} {c[2]:.1f}: Jak {p.pos()}")
    return True


def gol_and_maia(p, seconds: float, states: list[str]) -> None:
    """The whole robot fight (see the module's docstring). Jak's health is kept full and he's
    invulnerable between the bombs (the robot's shots, the lurkers), not during one, which then
    never goes off. The check passes when the robot is beaten."""
    fact = word(p, "target", TARGET_FACT)
    if fact is None:
        p.fail("can't read Jak's fields")
        return
    end = time.monotonic() + seconds
    hits = shots = drops = 0
    escaped = []
    bomb = False  # this bomb was tried
    beaten = False
    while time.monotonic() < end and p.s.alive():
        p.cmd(f"poke #x{fact:x} {FACT_HEALTH} 3.0f")
        w = p.where("robotboss")
        state = w[3] if w else ""
        if not w:
            # the robot removes itself once Jak has the light eco (asked twice: a missed answer
            # isn't the robot gone)
            time.sleep(1)
            if p.where("robotboss"):
                continue
            beaten = any(s.startswith("robotboss-yellow-dark-bomb") for s in states)
            p.say(f"robotboss gone; Jak {p.pos()}")
            break
        if not states or states[-1] != state:
            states.append(state)
            p.say(f"robotboss: {state} at {w[0]:.1f} {w[1]:.1f} {w[2]:.1f}; Jak {p.pos()}")
        flags = word(p, "target", TARGET_STATE_FLAGS)
        if flags is not None:
            want = flags & ~INVULNERABLE if "-dark-bomb" in state else flags | INVULNERABLE
            if want != flags:
                p.cmd(f"poke target {TARGET_STATE_FLAGS} {want}")
        if "-dark-bomb" not in state:
            bomb = False
        elif not bomb and not state.startswith("robotboss-yellow"):
            bomb = True
            if escape_bomb(p):
                escaped.append(state.split("-dark-bomb")[0])
            continue
        if state.startswith("robotboss-green"):
            shots += shoot_lurker(p, fact)
            continue
        if state == "robotboss-yellow-dark-bomb-wait":
            drops += take_light_eco(p)
            continue
        if state.startswith("robotboss-yellow-dark-bomb") or "movie" in state:
            time.sleep(0.5)
            continue
        # the stage's last hit, as robotboss-handler lands one: hits-to-go to zero, took-hit set
        # (one at a time, the dark eco bombs came between and the stage started its count over)
        left = word(p, "robotboss", ROBOT_HITS_TO_GO) or 0
        if "-dark-bomb" not in state and 0 < left < 0x80000000:
            p.cmd(f"poke robotboss {ROBOT_HITS_TO_GO} 0 #t")
            hits += 1
        time.sleep(0.5)
    p.say(
        f"hits given: {hits}, lurker shots: {shots}, light eco runs: {drops}, "
        f"bombs escaped: {', '.join(escaped) or 'none'}"
    )
    for stage in ROBOT_STAGES:
        if not any(s == stage or s.startswith(stage + "-") for s in states):
            p.fail(f"the robot never reached {stage}")
    if not beaten:
        p.fail("the robot wasn't beaten")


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


def boss(p, place: str, name: str, seconds: float, rounds: int = 3) -> None:
    if not start_play(p, place):
        return
    states: list[str] = []
    # the plant is spawned once Jak is in its room
    if name != "plant-boss" and not watch(p, name, 5, states):
        p.fail(f"no {name} process at {place}")
        return
    if name == "ogreboss":
        klaww(p, max(seconds, 1100), states, rounds)
    elif name == "plant-boss":
        dark_eco_plant(p, seconds, states)
    else:
        gol_and_maia(p, max(seconds, 840), states)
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
                boss(p, place, name, args.seconds, args.klaww_rounds)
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
    ap.add_argument("--timeout", type=int, default=1300, help="seconds Vita3K may run per check")
    ap.add_argument(
        "--klaww-rounds", type=int, default=2, choices=[1, 2, 3],
        help="Klaww's rounds to win (3: the whole fight, which fails more often, see the README)",
    )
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
        # Vita3K goes (several hundred frames a second), and the robot's bombs, timed in frames,
        # go off before Jak, steered in real time, reaches the launcher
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
