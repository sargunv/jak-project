"""Geyser Rock's training course played by pad input (vita-play.py, step 5).

The power cells the warp gate's switch wants, the way a player gets them:

- the cell on the path (training-gimmie);
- the seven scout flies (training-buzzer): their crates are iron, so Jak breaks each with an
  uppercut (r1 + square) or, when he's on top of one, a dive (x, then square);
- the cell behind the precursor door (training-door): Jak fills up with blue eco at the vent on
  the ridge and runs to the door, which opens for him while the eco lasts;
- the cell at the top of the cliff (training-climb): a climb of ledges, jump by jump.

The route (level-nav.py training) holds the first three, then the way back to the warp gate's
switch. The door's way is set by hand in level-nav.py from where Jak stood in Vita3K (the mesh
lacks the plank bridge to the vent). The cliff stopped Jak where the mesh shows a way, so
vita-play.py gives that cell (`level-nav.py training --cliff` adds it to the route).

Jak follows a route of waypoints (training-route.json) with the left stick, which the runtime's
`walk` command aims every frame from his position and the camera, and jumps where the route
jumps. The
route was planned over the level's collision mesh, with crates and training dummies kept out of
the way, by vita/scripts/level-nav.py; it holds positions only.

If Jak dies on the way (he comes back at a checkpoint), he walks the course's route from its
waypoint nearest to him back to where he was, and the leg starts over.
"""

import json
import math
import pathlib
import re
import time

ROUTE = pathlib.Path(__file__).with_name("training-route.json")
# fact-info-target's eco-type and eco-level, and process-drawable's fact (all-types.gc)
TARGET_FACT = 144
FACT_ECO_TYPE = 40
FACT_ECO_LEVEL = 44
ECO_BLUE = 3
# Jak's states while the game holds him (a hint, a power cell's moment)
HELD = ("target-grab", "target-clone-anim")


def walk(p, x: float, z: float, radius: float = 1.2, extra: str = "", timeout: float = 20) -> str:
    """Steers Jak toward (x, z) with the runtime's `walk` (the stick, every frame, camera relative)
    and waits for it: returns arrived, stuck, timeout or off."""
    p.cmd(f"walk {x:.2f} {z:.2f} {radius} {extra}".rstrip())
    end = time.monotonic() + timeout
    r = ""
    while time.monotonic() < end and p.s.alive():
        r = p.cmd("walked")
        m = re.search(r"ok walked (\S+)", r)
        if m and m.group(1) != "walking":
            return m.group(1)
        time.sleep(0.05)
    p.cmd("walk off")
    return "timeout"


def jump_to(p, x: float, y: float, z: float, hold: int = 12, again: bool = False):
    """Jumps toward (x, z), x held `hold` frames (twice: a double jump), steering all the way."""
    walk(p, x, z, 0.8, f"x {hold}{' again' if again else ''} max 90", timeout=10)
    p.wait_frames(10)
    return p.pos()


def landed(q, x: float, y: float, z: float) -> bool:
    """Jak (pos) stands where a jump to (x, y, z) lands: near it, on its level or on something
    there (a crate)."""
    return -1.0 < q[1] - y < 3.0 and math.hypot(q[0] - x, q[2] - z) < 3.0


def held(p, timeout: float = 60) -> bool:
    """Waits while the game holds Jak (target-grab: a hint, a cell's moment): True if it did."""
    q = p.pos()
    if not q or q[3] not in HELD:
        return False
    end = time.monotonic() + timeout
    while time.monotonic() < end and p.s.alive():
        q = p.pos()
        if not q or q[3] not in HELD:
            break
        time.sleep(0.5)
    return True


def dead(p) -> bool:
    q = p.pos()
    return bool(q and q[3] == "target-death")


def follow(p, wps: list, log) -> bool:
    """Walks the waypoints [x, y, z, kind]; kind "jump" jumps up to that one."""
    for i, (x, y, z, kind) in enumerate(wps[1:], 1):
        if kind == "jump":
            px, _, pz, _ = wps[i - 1]
            q = None
            # a jump, a higher one, then double jumps
            for hold, again in ((12, False), (20, False), (10, True), (14, True)):
                held(p)
                walk(p, px, pz, 0.7, timeout=8)  # to where he jumps from
                q = jump_to(p, x, y, z, hold, again)
                if held(p):  # a hint stopped him on the way
                    q = p.pos()
                if not q or landed(q, x, y, z) or q[3] == "target-death":
                    break
            if q and not landed(q, x, y, z):
                log(f"jump to {x:.1f} {y:.1f} {z:.1f} fell short: {q}")
                return False
        else:
            last = i == len(wps) - 1
            for tries in range(6):
                if tries == 3 and not last:
                    # still not there: on to the next waypoint, around whatever's in the way
                    nx, _, nz, nk = wps[i + 1]
                    if nk == "walk" and walk(p, nx, nz, 1.6) == "arrived":
                        break
                r = walk(p, x, z, 1.0 if last else 1.6)
                if r == "arrived":
                    break
                if held(p):
                    continue
                # against something: jump while steering, then on
                log(f"{r} on the way to {x:.1f} {y:.1f} {z:.1f}, at {p.pos()}: jump")
                walk(p, x, z, 1.0, "x 14 max 60", timeout=5)
            else:
                log(f"didn't reach {x:.1f} {y:.1f} {z:.1f}: {p.pos()}")
                return False
        if dead(p):
            return False
    return True


def wait_respawn(p, log) -> None:
    end = time.monotonic() + 60
    while time.monotonic() < end and p.s.alive():
        q = p.pos()
        if q and q[3] in ("target-stance", "target-walk", "target-stance-ambient"):
            log(f"back at {q[0]:.1f} {q[1]:.1f} {q[2]:.1f}")
            p.wait_frames(30)
            return
        time.sleep(1)


def back_to(p, done: list, log) -> bool:
    """After a death: from the course's waypoint nearest to Jak to the end of `done`."""
    q = p.pos()
    if not q or not done:
        return False
    k = min(range(len(done)), key=lambda i: math.dist(done[i][:3], q[:3]))
    log(f"back along the course from waypoint {k} of {len(done)}")
    return follow(p, [[*list(q[:3]), "walk"], *done[k:]], log)


def word(p, obj: str, offset: int) -> int | None:
    m = re.search(r"words #x([0-9a-f]+)", p.cmd(f"peek {obj} {offset} 1"))
    return int(m.group(1), 16) if m else None


def blue_eco(p) -> float:
    """Jak's blue eco level (0 without blue eco)."""
    fact = word(p, "target", TARGET_FACT)
    if not fact:
        return 0.0
    m = re.search(
        r"floats \S+ (\S+) words #x([0-9a-f]+)", p.cmd(f"peek #x{fact:x} {FACT_ECO_TYPE} 2")
    )
    if not m or int(m.group(2), 16) != ECO_BLUE:
        return 0.0
    return float(m.group(1))


def break_crate(p, name: str, log) -> bool:
    w = p.where(name)
    if not w:
        return True
    x, y, z, _ = w
    for attempt in range(4):
        walk(p, x, z, 1.9, timeout=8)
        q = p.pos()
        if q and q[1] > y + 1.2:
            # on top of it: a dive
            p.press("x", frames=6, wait=6)
            p.press("square", frames=4, wait=50)
        else:
            # face it: a step toward it, too short to get there
            walk(p, x, z, 1.5, "max 4", timeout=3)
            p.cmd("pad r1 for 8")
            p.wait_frames(6)
            p.press("r1+square", frames=6, wait=40)
        if not p.where(name):
            p.wait_frames(90)  # the scout fly comes out and flies to Jak
            return True
        log(f"{name} still there after try {attempt + 1}, Jak at {p.pos()}")
    return False


def cells(p) -> int:
    m = re.search(r"cells (\d+)", p.cmd("cells"))
    return int(m.group(1)) if m else -1


def leg(p, lg: dict, log) -> bool:
    kind, target = lg["kind"], lg["target"]
    wps = lg["wps"]
    # from the waypoint nearest to Jak (after a death, or a start elsewhere)
    q = p.pos()
    if q:
        k = min(range(len(wps)), key=lambda i: math.dist(wps[i][:3], q[:3]))
        wps = [[*q[:3], "walk"], *wps[k:]]
    if not follow(p, wps, log):
        return False
    gx, _gy, gz = lg["goal"]
    if kind == "cell":
        before = cells(p)
        end = time.monotonic() + 30
        while time.monotonic() < end and p.where(target):
            walk(p, gx, gz, 0.5, timeout=5)
            time.sleep(0.5)
        if p.where(target):
            log(f"{target} not picked up (cells {before})")
            return False
        p.wait_frames(240)  # the cell's victory moment
        return True
    if kind == "crate":
        return break_crate(p, target, log)
    if kind == "vent":
        # Jak stands in the vent's eco until he's full of blue eco
        end = time.monotonic() + 20
        while time.monotonic() < end and blue_eco(p) <= 0:
            walk(p, gx, gz, 0.5, timeout=3)
            time.sleep(0.3)
        level = blue_eco(p)
        log(f"blue eco: {level}")
        return level > 0
    return True


# the game-task each of the route's cells closes (game-task-h.gc): the scout flies' cell comes
# with the seventh fly
TASKS = {
    "fuel-cell-55": "training-gimmie",
    "crate-2961": "training-buzzer",
    "fuel-cell-53": "training-door",
    "fuel-cell-54": "training-climb",
}


def course(p, log=print, played: set | None = None) -> bool:
    """Plays the route's legs. Returns True when every leg is done; `played` gets the tasks
    (TASKS) whose cells Jak collected."""
    legs = json.loads(ROUTE.read_text())
    done: list = []
    for lg in legs:
        t0 = time.monotonic()
        ok = False
        died = False
        for _attempt in range(3):
            if died and not back_to(p, done, log):
                continue
            ok = leg(p, lg, log)
            if ok:
                break
            died = dead(p)
            if died:
                log(f"Jak died on the way to {lg['target']}")
                wait_respawn(p, log)
        log(
            f"{lg['kind']} {lg['target']}: {'ok' if ok else 'FAILED'} in "
            f"{time.monotonic() - t0:.0f} s, {p.cmd('cells')}"
        )
        if not ok:
            return False
        if played is not None and lg["target"] in TASKS:
            played.add(TASKS[lg["target"]])
        done += lg["wps"]
    return True
