"""Play Jak 1 on the Vita runtime in Vita3K from boot into Sandover, with the display and sound.

Runs out/build/Release-vita/game/opengoal.vpk (mise run vita:runtime) with the data bundle (mise
run vita:data) as a player would, with pad input sent through the command channel
(game/vita/vita_commands.cpp, `pad`), not in deterministic mode:

1. boot to the title and wait for "press start" (target-title-wait);
2. start, New Game, the first save slot: the game saves to the memory card and starts the intro;
3. the intro plays until Jak stands at Geyser Rock (training);
4. at Geyser Rock: run forward, jump, punch, spin, checked by Jak's position, height and states;
5. the warp gate's switch opens only with Geyser Rock's four power cells: Jak plays the training
   course for them by pad (training_course.py: the cell on the path, the seven scout fly crates,
   the precursor door's cell with blue eco from the vent, and the cliff's cell, then down on the
   blue eco platform). That route is slow and breaks easily, so by default the four cells are
   given as their pickups give them (adjust *game-info* 'fuel-cell <task>) and the course is
   skipped; --play-course plays it. A cell the route leaves out (level-nav.py training
   --no-cliff) is given;
6. Jak walks onto the switch, then to the warp gate, steered by the left stick from his position
   (a closed loop: each step corrects the stick for the camera from how he moved the step before),
   and circle, circle uses the gate to Sandover (village1), where he runs;
7. a save in Sandover to the first slot, as the game's checkpoints make (auto-save-command);
8. a second boot: start, Load Game, the first slot, until Jak stands in Sandover again.

Screenshots of Vita3K's window at each step, the game's log, and the sound mixer's output
(--audio-dump: a WAV and the sounds started) go to out/vita/play/. The check fails when a step
doesn't happen, when a phase is silent, or on OpenGL errors.

    python3 vita/scripts/vita-play.py [--keep-card] [--vpk PATH]

Each run starts from an empty memory card and default settings unless --keep-card.
"""

import argparse
import math
import pathlib
import re
import shutil
import struct
import sys
import time
import wave

import training_course
import vita_session

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out/vita/play"
SAVE_FOLDER = "memcards/Mcd001.ps2/BASCUS-97124AYBABTU!"  # Jak 1's saves, as on a PS2 card
# Jak 1's training tasks the warp gate switch wants closed (villagep-obs.gc, game-task-h.gc)
TRAINING_CELLS = {
    "training-gimmie": 92,
    "training-door": 93,
    "training-climb": 94,
    "training-buzzer": 95,
}
# game-task intro and task-status need-resolution (game-task-h.gc, task-control-h.gc)
TASK_INTRO = 109
TASK_NEED_RESOLUTION = 7
IN_PLAY = re.compile(r"target-(stance|walk|run|duck|jump|double-jump|falling|attack|hit-ground)")


class Play:
    def __init__(self, s: vita_session.Session):
        self.s = s
        self.shots: list[tuple[int, str]] = []
        self.shot_n = 1  # vita3k-run.sh's own screenshot at 0 s is screenshot-1
        self.marks: list[tuple[str, float]] = []  # phase name, seconds of audio at its start
        self.failures: list[str] = []
        self.saved = False
        self.steer = None  # (phi, hand) once learned: see steer_to

    def say(self, text: str):
        print(f"{self.s.elapsed():6.0f} s: {text}", flush=True)

    def fail(self, text: str):
        self.say("FAIL: " + text)
        self.failures.append(text)

    def shot(self, label: str):
        if self.s.shot():
            self.shot_n += 1
            self.shots.append((self.shot_n, label))

    def cmd(self, line: str, timeout: float = 30) -> str:
        return self.s.command(line, timeout=timeout)

    def mark(self, phase: str):
        """Notes where a phase starts in the audio dump (from the mixer's sample count)."""
        self.marks.append((phase, audio_seconds(self.s.data / "log/play.wav")))

    def frames(self) -> int:
        m = re.search(r"ok frames (\d+)", self.cmd("frames"))
        return int(m.group(1)) if m else -1

    def wait_frames(self, n: int, timeout: float = 30):
        start = self.frames()
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.s.alive() and self.frames() - start < n:
            time.sleep(0.2)

    def press(self, buttons: str, frames: int = 6, wait: int = 20):
        self.cmd(f"pad {buttons} for {frames}")
        self.wait_frames(frames + wait)

    def level(self) -> tuple[str, str]:
        m = re.search(
            r"ok level #x[0-9a-f]+ (?:symbol )?(\S+) target-state (.*)",
            self.cmd("level"),
        )
        if not m:
            return "#f", "#f"
        state = m.group(2).split()[-1]
        return m.group(1), state

    def pos(self) -> tuple[float, float, float, str] | None:
        m = re.search(r"ok pos (\S+) (\S+) (\S+) target-state (\S+)", self.cmd("pos"))
        if not m:
            return None
        return float(m.group(1)), float(m.group(2)), float(m.group(3)), m.group(4)

    def where(self, name: str) -> tuple[float, float, float, str] | None:
        r = self.cmd(f"where {name}")
        m = re.search(r"pos (\S+) (\S+) (\S+)(?: state \S+ (?:symbol )?(\S+))?", r)
        if not m:
            return None
        return float(m.group(1)), float(m.group(2)), float(m.group(3)), m.group(4) or ""

    def stick_step(self, angle: float, frames: int, mag: int = 127, buttons: str = "-"):
        """Holds the left stick at angle (0 forward, pi/2 right) for frames; Jak's movement."""
        p = self.pos()
        lx = round(128 + mag * math.sin(angle))
        ly = round(128 - mag * math.cos(angle))
        self.cmd(f"pad {buttons} {lx} {ly} for {frames}")
        self.wait_frames(frames + 2)
        q = self.pos()
        if not p or not q:
            return None, q
        return (q[0] - p[0], q[2] - p[2]), q

    def steer_to(self, x: float, z: float, radius: float, max_steps: int = 60) -> bool:
        """Walks Jak to within radius meters of (x, z). The stick is camera relative: two probes
        (forward, then right) give the angle from the stick's directions to the world's and
        whether one is mirrored, and each step's movement corrects the angle as the camera
        turns."""
        log = open(self.s.out.parent / "steer.txt", "a")  # noqa: SIM115
        log.write(f"to {x:.2f} {z:.2f} within {radius}\n")
        if self.steer is None:
            fwd, _ = self.stick_step(0.0, 12)
            right, _ = self.stick_step(math.pi / 2, 12)
            if not fwd or not right or math.hypot(*fwd) < 0.1 or math.hypot(*right) < 0.1:
                log.write(f"probes didn't move him: {fwd} {right}\n")
                return False
            a_fwd, a_right = math.atan2(*fwd), math.atan2(*right)
            # world angle = phi + hand * stick angle
            self.steer = (a_fwd, 1 if math.sin(a_right - a_fwd) > 0 else -1)
            log.write(f"probes: forward {a_fwd:.2f}, right {a_right:.2f}\n")
        phi, hand = self.steer
        stuck = 0
        for _ in range(max_steps):
            p = self.pos()
            if not p:
                return False
            dx, dz = x - p[0], z - p[2]
            dist = math.hypot(dx, dz)
            log.write(f"at {p[0]:.2f} {p[1]:.2f} {p[2]:.2f} {p[3]} dist {dist:.2f}\n")
            if dist < radius:
                self.cmd("pad off")
                self.steer = (phi, hand)
                log.close()
                return True
            stick = hand * (math.atan2(dx, dz) - phi)
            # shorter, slower steps when close, so he doesn't overshoot
            frames = max(4, min(20, int(dist / 0.25)))
            if stuck == 0:
                moved, _ = self.stick_step(stick, frames, 127 if dist > 2 else 70)
            elif stuck % 2 == 1:
                # against something: jump over it, the stick still toward the target
                log.write("stuck: jump\n")
                moved, _ = self.stick_step(stick, 30, 127, "x")
            else:
                # still: a step to one side, then the other
                side = math.pi / 2 if stuck % 4 == 2 else -math.pi / 2
                log.write("stuck: step aside\n")
                moved, _ = self.stick_step(stick + side, 20)
            if moved and math.hypot(*moved) > 0.3:
                if stuck == 0:
                    phi = math.atan2(*moved) - hand * stick
                stuck = 0
            else:
                stuck += 1
        self.cmd("pad off")
        self.steer = (phi, hand)
        log.close()
        return False


def audio_seconds(wav: pathlib.Path) -> float:
    """Seconds of audio in the dump so far (48 kHz 16-bit stereo after a 44-byte header)."""
    try:
        return max(0, wav.stat().st_size - 44) / (48000 * 4)
    except FileNotFoundError:
        return 0.0


def phase_levels(
    wav: pathlib.Path, marks: list[tuple[str, float]]
) -> list[tuple[str, float | None]]:
    """RMS level (dBFS) of the mixer's output in each phase."""
    raw = wav.read_bytes()[44:]
    n = len(raw) // 4
    out = []
    bounds = [m[1] for m in marks] + [n / 48000]
    for i, (name, start) in enumerate(marks):
        a, b = int(start * 48000), int(bounds[i + 1] * 48000)
        if b - a < 2 * 48000:  # too short to tell (a phase --start skips)
            out.append((name, None))
            continue
        # every 16th frame is plenty for a level
        samples = struct.unpack_from(f"<{(b - a) * 2}h", raw, a * 4)[::32]
        rms = math.sqrt(sum(v * v for v in samples) / max(1, len(samples)))
        out.append((name, 20 * math.log10(rms / 32768) if rms > 0 else -999.0))
    return out


def name_shots(run_dir: pathlib.Path, p: Play, out: pathlib.Path):
    """Copies a run's screenshots to out under their step's names. vita3k-run.sh names them by
    Vita3K's frame; the first is its own, at 0 s."""
    taken = sorted(run_dir.glob("screenshot-*.png"), key=lambda f: int(f.stem.split("-")[1]))[1:]
    if len(taken) != len(p.shots):
        print(f"warning: {len(taken)} screenshots for {len(p.shots)} asked")
    for src, (_, label) in zip(taken, p.shots, strict=False):
        shutil.copy2(src, out / f"{len(list(out.glob('[0-9][0-9]-*.png'))) + 1:02d}-{label}.png")
    print("screenshots: " + ", ".join(label for _, label in p.shots))


def run(args) -> bool:
    out = pathlib.Path(args.out)
    data = vita_session.data_dir()
    if not args.keep_card:
        for d in ("memcards", "config"):
            shutil.rmtree(data / d, ignore_errors=True)
    # the default command line (with the display), plus the sound mixer's output to a WAV
    (data / "args.txt").write_text("+ --audio-dump ux0:data/opengoal/log/play.wav\n")
    if args.env:
        (data / "env.txt").write_text("".join(e + "\n" for e in args.env))
    else:
        (data / "env.txt").unlink(missing_ok=True)
    for f in ("log/play.wav", "log/play.events.txt"):
        (data / f).unlink(missing_ok=True)
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    vpk = pathlib.Path(args.vpk)
    with vita_session.Session(out / "vita3k", timeout=args.timeout, vpk=vpk, screenshots=True) as s:
        p = Play(s)
        play(p, args)
        s.stop()
    for f in ("log/play.wav", "log/play.events.txt"):
        if (data / f).exists():
            shutil.copy2(data / f, out / pathlib.Path(f).name)
    name_shots(out / "vita3k", p, out)
    if p.saved and not args.no_restore:
        (data / "args.txt").unlink()  # the default command line, without the audio dump
        with vita_session.Session(
            out / "vita3k-restore", timeout=900, vpk=vpk, screenshots=True
        ) as s2:
            restored = Play(s2)
            restore(restored)
            s2.stop()
        p.failures += restored.failures
        name_shots(out / "vita3k-restore", restored, out)
    elif not p.saved and not p.failures:
        p.failures.append("no save in Sandover")
    log = (
        (out / "vita3k/jak1.log").read_text(errors="replace")
        if (out / "vita3k/jak1.log").exists()
        else ""
    )
    gl_errors = re.findall(r".*\[vita\] OpenGL error.*", log)
    print(f"OpenGL errors: {len(gl_errors)}")
    if gl_errors:
        p.failures.append(f"{len(gl_errors)} OpenGL errors")
    for bad in re.findall(r".*(?:has overrun heap|\[vita\] call to .* without native code).*", log)[
        :5
    ]:
        p.failures.append(bad)
    # sound: each phase must be audible
    wav = out / "play.wav"
    if wav.exists() and p.marks:
        with wave.open(str(wav)) as w:
            print(f"audio: {w.getnframes() / w.getframerate():.0f} s at {w.getframerate()} Hz")
        events = (
            (out / "play.events.txt").read_text(errors="replace")
            if (out / "play.events.txt").exists()
            else ""
        )
        plays = [float(t) for t in re.findall(r"^([0-9.]+) play ", events, re.MULTILINE)]
        bounds = [m[1] for m in p.marks[1:]] + [1e9]
        for (name, db), (_, t0), t1 in zip(
            phase_levels(wav, p.marks), p.marks, bounds, strict=True
        ):
            n = sum(1 for t in plays if t0 <= t < t1)
            if db is None:
                print(f"  {name}: under 2 s")
                continue
            print(f"  {name}: {db:.1f} dBFS, {n} sounds started")
            if db < -60:
                p.failures.append(f"no sound in {name} ({db:.1f} dBFS)")
        print(
            f"  {len(re.findall(r'^[0-9.]+ play ', events, re.MULTILINE))} sounds started, "
            f"{len(re.findall(r'^[0-9.]+ stream ', events, re.MULTILINE))} streams"
        )
    else:
        p.failures.append("no audio dump")
    # the new game's save, and the one in Sandover: the first slot's bank
    folder = data / SAVE_FOLDER
    saves = sorted(f.name for f in folder.glob("*")) if folder.exists() else []
    print(f"memory card: {', '.join(saves) or 'nothing'}")
    bank0 = folder / "bank0.bin"
    if not args.start and (not bank0.exists() or not any(bank0.read_bytes())):
        p.failures.append("no save in the first slot")
    for f in p.failures:
        print(f"FAIL: {f}")
    print("OK" if not p.failures else "FAILED")
    return not p.failures


def play(p: Play, args):
    s = p.s
    # 1. the title
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("no title screen")
        return
    p.mark("title")
    lev, state = "#f", "#f"
    end = time.monotonic() + 240
    while time.monotonic() < end and s.alive():
        lev, state = p.level()
        if state == "target-title-wait":
            break
        time.sleep(2)
    if state != "target-title-wait":
        p.fail(f"the title never says press start ({state})")
        return
    p.say("title: press start")
    p.wait_frames(60)
    p.shot("title")

    if args.start:
        # for working on the later steps: a continue point instead of a new game and the intro
        p.mark("menu")
        while s.alive() and p.cmd(f"start {args.start}").startswith("busy"):
            time.sleep(2)
        p.say(f"started {args.start} through the command channel")
        # what the intro's last scene does (sage.gc, play-anim!): without it the sage in Sandover
        # still needs the intro's introduction, and its scene (sage-intro-sequence-d1, whose art
        # the intro loads) stalls the arrival ("loader stall on art")
        r = p.cmd(f"call close-specific-task! {TASK_INTRO} {TASK_NEED_RESOLUTION}")
        p.say(f"intro task closed: {r}")
    else:
        # 2. start, New Game, slot 1
        p.mark("menu")
        p.press("start", wait=40)
        if p.cmd("get *progress-process*").endswith("#f"):
            p.fail("start didn't open the menu")
            return
        p.shot("menu")
        p.press("x", wait=40)  # New Game
        p.shot("new-game-slots")
        p.press("x", wait=10)  # the first slot: empty, so the game saves there
        p.say("new game in slot 1")

    # 3. the intro, until Jak stands at Geyser Rock
    p.mark("intro")
    end = time.monotonic() + args.intro_timeout
    shots = 0
    next_shot = time.monotonic() + 20
    seen = set()
    while time.monotonic() < end and s.alive():
        lev, state = p.level()
        seen.add(lev)
        if lev == "training" and IN_PLAY.match(state):
            break
        if time.monotonic() > next_shot and shots < 6:
            shots += 1
            p.shot(f"intro-{shots}")
            next_shot = time.monotonic() + 25
        time.sleep(2)
    if not (lev == "training" and IN_PLAY.match(state)):
        p.fail(f"no Geyser Rock after the intro (level {lev}, {state}; saw {sorted(seen)})")
        return
    p.say(f"Geyser Rock: {state} (levels on the way: {sorted(seen)})")
    p.wait_frames(60)
    p.shot("geyser-rock")

    # 4. Jak moves under pad input
    p.mark("geyser-rock")
    start = p.pos()
    # left stick forward, 3/4 of a second; where he went, to come back the same way
    trail = [start]
    p.cmd("pad - 128 0 for 45")
    end = time.monotonic() + 10
    f0 = p.frames()
    while time.monotonic() < end and p.frames() - f0 < 50:
        trail.append(p.pos())
    after = p.pos()
    trail = [t for t in trail if t]
    moved = math.dist((start[0], start[2]), (after[0], after[2]))
    p.say(f"stick forward 45 frames: moved {moved:.1f} m")
    if moved < 3:
        p.fail(f"Jak didn't run ({moved:.1f} m)")
    p.shot("geyser-rock-ran")
    p.cmd("track 60")
    p.press("x", frames=10, wait=55)
    m = re.search(r"y (\S+) (\S+) states (\S+)", p.cmd("tracked"))
    if m:
        p.say(f"x: height {float(m.group(2)) - float(m.group(1)):.2f} m, states {m.group(3)}")
        if "target-jump" not in m.group(3):
            p.fail("x didn't jump")
    p.cmd("track 40")
    p.press("square", frames=6, wait=40)
    p.press("circle", frames=6, wait=40)
    m = re.search(r"states (\S+)", p.cmd("tracked"))
    states = m.group(1) if m else "-"
    p.say(f"square, circle: states {states}")
    if "target-attack" not in states and "target-running-attack" not in states:
        p.fail("square and circle didn't attack")

    # 5. the four power cells: as their pickups would, or the training course by pad
    # (training_course.py, --play-course)
    if not args.play_course:
        for name, task in TRAINING_CELLS.items():
            bits = struct.unpack("<I", struct.pack("<f", task))[0]  # the task, as a float's bits
            r = p.cmd(f"method *game-info* 10 'fuel-cell #x{bits:x} #f")
            if not r.startswith("ok"):
                p.fail(f"couldn't give {name}: {r}")
        p.say(p.cmd("cells") + " (given through the command channel)")
    else:
        p.mark("course")
        # from where Geyser Rock starts: back the way he ran
        for t in reversed(trail[:-1]):
            p.steer_to(t[0], t[2], 1.5, max_steps=15)
        t0 = time.monotonic()
        played: set = set()
        done = training_course.course(p, log=p.say, played=played)
        p.say(
            f"training course: {'done' if done else 'FAILED'} in {time.monotonic() - t0:.0f} s, "
            f"played {', '.join(sorted(played)) or 'nothing'}; {p.cmd('cells')}"
        )
        p.shot("course")
        if not done:
            p.fail("the training course wasn't finished")
            return
        trail = []
        # a cell the route leaves out (made with --no-cliff), as its pickup would
        for name, task in TRAINING_CELLS.items():
            if name not in played:
                bits = struct.unpack("<I", struct.pack("<f", task))[0]
                p.cmd(f"method *game-info* 10 'fuel-cell #x{bits:x} #f")
                p.say(f"{name}: given")

    # 6. the switch, then the warp gate
    sw = p.where("warp-gate-switch*")
    if not sw:
        p.fail("no warp-gate-switch")
        return
    p.say(f"switch at {sw[0]:.1f} {sw[1]:.1f} {sw[2]:.1f} ({sw[3]})")
    # back the way he came, then onto the switch
    for t in reversed(trail[:-1]):
        p.steer_to(t[0], t[2], 1.5, max_steps=15)
    p.steer_to(sw[0], sw[2], 0.8)
    p.wait_frames(60)
    sw = p.where("warp-gate-switch*")
    p.say(f"switch: {sw[3] if sw else '?'}")
    if not sw or "down" not in sw[3]:
        p.fail(f"the switch didn't go down ({sw})")
        return
    p.shot("switch")
    gate = None
    end = time.monotonic() + 20
    while not gate and time.monotonic() < end and s.alive():
        gate = p.where("warp-gate")  # spawned by the switch once it's down
        time.sleep(1)
    if not gate:
        p.fail("no warp gate after the switch")
        return
    p.say(f"warp gate at {gate[0]:.1f} {gate[1]:.1f} {gate[2]:.1f} ({gate[3]})")
    p.steer_to(gate[0], gate[2], 2.5)
    p.wait_frames(30)
    p.shot("warp-gate")
    p.mark("warp")
    # circle uses the gate (its state goes from idle to active, the menu), circle again warps to
    # the next stop, Sandover (active to use). A press the game didn't take is made again.
    for want, label in (("active", "warp-gate-menu"), ("use", None)):
        for _ in range(5):
            p.press("circle", wait=40)
            gate = p.where("warp-gate")
            if not gate or gate[3] != ("idle" if want == "active" else "active"):
                break
        p.say(f"circle: warp gate {gate[3] if gate else 'gone'}")
        if label:
            p.shot(label)
    # Jak warps in at the sage's hut, and a cutscene plays the first time: in play once he's
    # been standing in village1 for three checks in a row
    end = time.monotonic() + 240
    steady = 0
    while time.monotonic() < end and s.alive() and steady < 3:
        lev, state = p.level()
        steady = steady + 1 if lev == "village1" and IN_PLAY.match(state) else 0
        if steady == 0 and lev == "village1" and "sandover-arrival" not in dict(p.shots).values():
            p.shot("sandover-arrival")
        time.sleep(2)
    if not (lev == "village1" and IN_PLAY.match(state)):
        p.fail(f"no Sandover after the warp gate (level {lev}, {state})")
        return
    p.say(f"Sandover: {state}")
    p.mark("sandover")
    p.wait_frames(120)
    p.shot("sandover")
    start = p.pos()
    p.cmd("pad - 128 0 for 90")
    p.wait_frames(100)
    after = p.pos()
    moved = math.dist((start[0], start[2]), (after[0], after[2]))
    p.say(f"Sandover, stick forward 90 frames: moved {moved:.1f} m")
    if moved < 3:
        p.fail(f"Jak didn't run in Sandover ({moved:.1f} m)")
    p.shot("sandover-ran")
    p.wait_frames(300)  # Sandover's music
    p.mark("end")

    # 7. a save in Sandover to the first slot, as the game's checkpoints make. A slot is two
    # banks that the game writes in turn (bank0 and bank1 for the first).
    banks = [s.data / SAVE_FOLDER / f"bank{i}.bin" for i in (0, 1)]

    def read_banks():
        return [b.read_bytes() if b.exists() else b"" for b in banks]

    before = read_banks()
    p.say("save: " + p.cmd("call auto-save-command 'save 0 0 *default-pool*"))
    end = time.monotonic() + 60
    while time.monotonic() < end and s.alive() and read_banks() == before:
        time.sleep(1)
    time.sleep(3)  # the rest of the save
    p.saved = read_banks() != before
    p.say("saved in Sandover" if p.saved else "FAIL: the save in Sandover wrote no bank")


def restore(p: Play):
    """8. Boots again and loads the save from the title's menu: Load Game, the first slot."""
    s = p.s
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("restore: no title screen")
        return
    end = time.monotonic() + 240
    state = "#f"
    while time.monotonic() < end and s.alive() and state != "target-title-wait":
        state = p.level()[1]
        time.sleep(2)
    p.press("start", wait=40)
    p.press("down", wait=20)  # Load Game
    p.shot("restore-menu")
    p.press("x", wait=40)
    p.shot("restore-slots")
    p.press("x", wait=10)  # the first slot
    end = time.monotonic() + 240
    steady = 0
    lev = "#f"
    while time.monotonic() < end and s.alive() and steady < 3:
        lev, state = p.level()
        steady = steady + 1 if lev == "village1" and IN_PLAY.match(state) else 0
        time.sleep(2)
    if steady < 3:
        p.fail(f"restore: the save didn't load into Sandover (level {lev}, {state})")
        return
    pos = p.pos()
    p.say(f"restored: village1 at {pos[0]:.1f} {pos[1]:.1f} {pos[2]:.1f}, {state}")
    p.wait_frames(60)
    p.shot("restored")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--vpk", default=str(vita_session.VPK))
    ap.add_argument("--out", default=str(OUT), help="output folder")
    ap.add_argument("--no-restore", action="store_true", help="don't boot again to load the save")
    ap.add_argument(
        "--env", action="append", default=[], help="NAME=VALUE for env.txt (repeatable)"
    )
    ap.add_argument(
        "--start",
        help="start this continue point from the title instead of a new game (to work on the "
        "later steps; the check then doesn't cover the menu, the save or the intro)",
    )
    ap.add_argument("--keep-card", action="store_true", help="keep the memory card and settings")
    ap.add_argument(
        "--play-course",
        action="store_true",
        help="play the training course by pad for Geyser Rock's cells instead of giving them "
        "through the command channel (slow and fragile)",
    )
    ap.add_argument(
        "--give-cells",
        action="store_true",
        help="no effect: giving the cells is the default (kept for old command lines)",
    )
    ap.add_argument("--timeout", type=int, default=2400, help="Vita3K's time limit, seconds")
    ap.add_argument(
        "--intro-timeout",
        type=int,
        default=600,
        help="seconds for the new game's intro to reach Geyser Rock",
    )
    args = ap.parse_args()
    sys.exit(0 if run(args) else 1)
