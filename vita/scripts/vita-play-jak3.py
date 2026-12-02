"""Play Jak 3 on the Vita runtime in Vita3K from boot into its first playable area, with the display
and sound.

Runs out/build/Release-vita-jak3/game/opengoal.vpk (mise run vita:runtime --game jak3) with its
data bundle (mise run vita:data --game jak3) as a player would, with pad input sent through the
command channel (game/vita/vita_commands.cpp: `pad` for buttons, `ctrl` for the left stick through
the Vita's controls), not in deterministic mode:

1. boot to the title and wait for "Press Start" (title-control's `wait`); on a first boot the
   title plays the intro's scenes before it, which triangle skips;
2. start, New Game, the first file: the game saves there and starts the intro (intro-start);
3. the intro's scenes play until Jak stands in a level and the player moves him (the first
   playable area); the game's notices (progress menu) are closed with x;
4. there: the left stick (Jak walks), then x (a jump), checked by his position and states;
5. a save to the first file through the game's own save (auto-save-user);
6. a second boot: start, Load Game, the first file, until Jak stands in that level again.

Screenshots of Vita3K's window at each step, the game's log, and the sound mixer's output
(--audio-dump: a WAV and the sounds started) go to out/vita/play-jak3/. The check fails when a step
doesn't happen, when a phase is silent, on OpenGL errors, or on calls to code that isn't there.

    python3 vita/scripts/vita-play-jak3.py [--keep-card] [--vpk PATH] [--no-restore]

Each run starts from an empty memory card and default settings unless --keep-card. Its Vita3K
state is $OG_VITA3K_STATE (vita_session.py), which needs Jak 3's bundle (vita-data.py --game jak3).
"""

import argparse
import math
import pathlib
import re
import shutil
import sys
import time
import wave

import vita_session

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out/vita/play-jak3"
VPK = ROOT / "out/build/Release-vita-jak3/game/opengoal.vpk"
SAVE_FOLDER = "memcards/Mcd001.ps2/BASCUS-97330AYBABTU!"  # Jak 3's saves, as on a PS2 card
ARGS = "args-jak3.txt"
# vita-play.py's step helpers (Play: commands, pad presses, screenshots, audio phases)
play1 = __import__("vita-play")
IN_PLAY = re.compile(r"target-(stance|walk|run|duck|jump|double-jump|falling|attack|hit-ground)")


class Play(play1.Play):
    def ctrl_stick(self, x: int, y: int, frames: int):
        """The Vita's left stick (0-255, y 0 up) for frames, through the controls' mapping."""
        self.cmd(f"ctrl - {x} {y} for {frames}")
        self.wait_frames(frames + 10)

    def title_state(self) -> str:
        m = re.search(r"title-control state \S+ (?:symbol )?(\S+)", self.cmd("where title-control"))
        return m.group(1) if m else "-"

    def menu_open(self, timeout: float = 20) -> bool:
        """Is the pause/title menu (*progress-process*) up, within timeout seconds?"""
        end = time.monotonic() + timeout
        while self.s.alive():
            if not self.cmd("get *progress-process*").endswith("#f"):
                return True
            if time.monotonic() > end:
                return False
            time.sleep(0.5)
        return False

    def menu_ready(self, timeout: float = 60) -> bool:
        """Waits until the menu (the progress process) has slid in and takes input (its state
        idle): a button pressed while it comes in is lost."""
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.s.alive():
            m = re.search(r"state \S+ (?:symbol )?(\S+)", self.cmd("where progress"))
            if m and m.group(1) == "idle":
                self.wait_frames(20)
                return True
            time.sleep(0.5)
        return False

    def menu_option(self) -> int:
        """The menu's highlighted line (progress's option-index, all-types.gc offset 348)."""
        m = re.search(r"words #x([0-9a-f]+)", self.cmd("peek progress 348 1"))
        return int(m.group(1), 16) if m else -1

    def wait_title_menu(self, timeout: float) -> bool:
        """Until the title says "Press Start". On a first boot (demo-state 0) the title plays the
        intro's scenes first (pre-intro-start: intro-drop .. intro-rescue, several minutes), then
        comes back: triangle skips each scene."""
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.s.alive():
            if self.title_state() == "wait":
                return True
            if self.cmd("where scene-player").startswith("ok"):
                self.press("triangle", wait=60)
                continue
            time.sleep(2)
        return False

    def playing(self) -> tuple[str, str]:
        """(level, target state) when Jak stands in a level outside the title and no scene
        plays (a scene-player process), else ('', why)."""
        lev, state = self.level()
        if lev in ("#f", "title") or not IN_PLAY.match(state):
            return "", f"{lev} {state}"
        if self.cmd("where scene-player").startswith("ok"):
            return "", f"{lev} {state} (a scene plays)"
        return lev, state


def read_banks(data: pathlib.Path) -> list[bytes]:
    banks = sorted((data / SAVE_FOLDER).glob("bank*.bin"))
    return [b.read_bytes() if b.exists() else b"" for b in banks]


def run(args) -> bool:
    out = pathlib.Path(args.out)
    data = vita_session.data_dir()
    if not args.keep_card:
        for d in ("memcards", "config"):
            shutil.rmtree(data / d, ignore_errors=True)
    # the default command line (with the display), plus the sound mixer's output to a WAV
    (data / ARGS).write_text("+ --audio-dump ux0:data/opengoal/log/play.wav\n")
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
    with vita_session.Session(
        out / "vita3k", timeout=args.timeout, vpk=vpk, screenshots=True, game="jak3"
    ) as s:
        p = Play(s)
        play(p, args)
        s.stop()
    for f in ("log/play.wav", "log/play.events.txt"):
        if (data / f).exists():
            shutil.copy2(data / f, out / pathlib.Path(f).name)
    play1.name_shots(out / "vita3k", p, out)
    if p.saved and not args.no_restore:
        (data / ARGS).write_text("+\n")  # the default command line, without the audio dump
        with vita_session.Session(
            out / "vita3k-restore", timeout=900, vpk=vpk, screenshots=True, game="jak3"
        ) as s2:
            restored = Play(s2)
            restore(restored, p.place)
            s2.stop()
        p.failures += restored.failures
        play1.name_shots(out / "vita3k-restore", restored, out)
    elif not p.saved and not p.failures and not args.no_restore:
        p.failures.append("no save in the first playable area")
    for run_dir in ("vita3k", "vita3k-restore"):
        path = out / run_dir / "jak3.log"
        if not path.exists():
            continue
        log = path.read_text(errors="replace")
        gl_errors = re.findall(r".*\[vita\] OpenGL error.*", log)
        print(f"{run_dir}: OpenGL errors: {len(gl_errors)}")
        if gl_errors:
            p.failures.append(f"{len(gl_errors)} OpenGL errors in {run_dir}")
        for bad in re.findall(
            r".*(?:has overrun heap|\[vita\] call to .* without native code|"
            r"differs from the one translated|Exception thrown from graphics loop).*",
            log,
        )[:5]:
            p.failures.append(bad)
        # Invalid accesses while the game runs; after "Shutting down game" they're Vita3K's
        # teardown under the EE worker (see vita-play-jak2.py), only reported.
        emu = out / run_dir / "vita3k.log"
        text = emu.read_text(errors="replace") if emu.exists() else ""
        running, _, teardown = text.partition("[run]: Shutting down game")
        bad = len(re.findall(r"Invalid (?:read|write) at", running))
        late = len(re.findall(r"Invalid (?:read|write) at", teardown))
        print(f"{run_dir}: invalid accesses in Vita3K's log: {bad} (after shutdown began: {late})")
        if bad:
            p.failures.append(f"{bad} invalid accesses in {run_dir}")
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
            play1.phase_levels(wav, p.marks), p.marks, bounds, strict=True
        ):
            n = sum(1 for t in plays if t0 <= t < t1)
            if db is None:
                print(f"  {name}: under 2 s")
                continue
            print(f"  {name}: {db:.1f} dBFS, {n} sounds started")
            if db < -60:
                p.failures.append(f"no sound in {name} ({db:.1f} dBFS)")
    else:
        p.failures.append("no audio dump")
    folder = data / SAVE_FOLDER
    saves = sorted(f.name for f in folder.glob("*")) if folder.exists() else []
    print(f"memory card: {', '.join(saves) or 'nothing'}")
    for f in p.failures:
        print(f"FAIL: {f}")
    print("OK" if not p.failures else "FAILED")
    return not p.failures


def play(p: Play, args):
    s = p.s
    p.place = ""
    # 1. the title
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("no title screen")
        return
    p.mark("title")
    if not p.wait_title_menu(600):
        p.fail(f"the title never says press start ({p.title_state()})")
        return
    p.say("title: press start")
    p.wait_frames(120)  # `wait` shows the logo for 2 s before it reads start
    p.shot("title")

    # 2. New Game, the first file
    p.mark("menu")
    p.press("start", wait=20)
    if not p.menu_open() or not p.menu_ready():
        p.fail("start didn't open the menu")
        return
    p.shot("menu")
    p.press("x", wait=20)  # New Game
    if not p.menu_ready():
        p.fail("New Game didn't show the files")
        return
    p.shot("new-game-files")
    # the first file: empty, so the game saves there. The title's level is wasintro, so the
    # intro's start shows as the title's process going away.
    presses = 0
    while p.title_state() != "-":
        if presses == 4:
            p.fail("New Game and the first file didn't start the intro")
            return
        if presses:
            p.menu_ready(10)
        p.press("x", wait=90)
        presses += 1
    p.say(f"new game in the first file ({presses} presses of x)")

    # 3. the intro, until Jak is the player's
    p.mark("intro")
    end = time.monotonic() + args.intro_timeout
    shots, next_shot = 0, time.monotonic() + 20
    seen: list[str] = []
    why = ""
    steady = 0
    lev = ""
    while time.monotonic() < end and s.alive() and steady < 3:
        cur = p.level()[0]
        if not seen or seen[-1] != cur:
            seen.append(cur)
        if cur not in ("#f", "title") and p.menu_open(0):
            p.shot("notice")
            p.press("x", wait=30)
            continue
        lev, why = p.playing()
        steady = steady + 1 if lev else 0
        if time.monotonic() > next_shot and shots < 12:
            shots += 1
            p.shot(f"intro-{shots}")
            next_shot = time.monotonic() + 25
        time.sleep(2)
    if steady < 3:
        p.fail(f"no playable area after the intro ({why}; saw {seen})")
        return
    p.place = lev
    p.say(f"first playable area: {lev}, {why} (levels on the way: {', '.join(seen)})")

    # 4. walk and jump
    p.mark("play")
    p.wait_frames(60)
    p.shot("playable")
    moved = 0.0
    for x, y, name in ((128, 0, "forward"), (128, 255, "back"), (0, 128, "left")):
        start = p.pos()
        p.ctrl_stick(x, y, 40)
        after = p.pos()
        moved = math.dist((start[0], start[2]), (after[0], after[2])) if start and after else 0
        p.say(f"stick {name} 40 frames: moved {moved:.1f} m")
        if moved >= 2:
            break
    if moved < 2:
        p.fail(f"Jak didn't walk ({moved:.1f} m)")
    p.shot("walked")
    p.cmd("track 60")
    p.press("x", frames=10, wait=55)
    m = re.search(r"y (\S+) (\S+) states (\S+)", p.cmd("tracked"))
    if m:
        p.say(f"x: height {float(m.group(2)) - float(m.group(1)):.2f} m, states {m.group(3)}")
        if "target-jump" not in m.group(3):
            p.fail("x didn't jump")
    p.wait_frames(300)  # the place's sound
    p.mark("end")
    if args.no_restore:
        return

    # 5. the save
    before = read_banks(s.data)
    p.say("save: " + p.cmd("call auto-save-user"))
    end = time.monotonic() + 60
    while time.monotonic() < end and s.alive() and read_banks(s.data) == before:
        time.sleep(1)
    time.sleep(3)  # the rest of the save
    p.saved = read_banks(s.data) != before
    p.say(f"saved in {lev}" if p.saved else "FAIL: the save wrote no bank")
    p.shot("saved")


def restore(p: Play, place: str):
    """6. Boots again and loads the save from the title's menu: Load Game, the first file."""
    s = p.s
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("restore: no title screen")
        return
    if not p.wait_title_menu(300):
        p.fail(f"restore: the title never says press start ({p.title_state()})")
        return
    p.wait_frames(120)  # `wait` shows the logo for 2 s before it reads start
    p.press("start", wait=20)
    if not p.menu_open() or not p.menu_ready():
        p.fail("restore: start didn't open the menu")
        return
    for _ in range(4):  # Load Game, the second line
        p.press("down", wait=20)
        if p.menu_option() == 1:
            break
    if p.menu_option() != 1:
        p.fail(f"restore: Load Game isn't highlighted (line {p.menu_option()})")
        return
    p.shot("restore-menu")
    p.press("x", wait=20)
    if not p.menu_ready():
        p.fail("restore: Load Game didn't show the files")
        return
    p.shot("restore-files")
    for _ in range(4):  # the first file
        p.press("x", wait=90)
        if p.title_state() == "-":
            break
        p.menu_ready(10)
    end = time.monotonic() + 300
    steady = 0
    lev, why = "", ""
    while time.monotonic() < end and s.alive() and steady < 3:
        lev, why = p.playing()
        steady = steady + 1 if lev == place else 0
        time.sleep(2)
    if steady < 3:
        p.fail(f"restore: the save didn't load into {place} ({lev} {why})")
        return
    pos = p.pos()
    p.say(f"restored: {place} at {pos[0]:.1f} {pos[1]:.1f} {pos[2]:.1f}, {why}")
    p.wait_frames(60)
    p.shot("restored")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--vpk", default=str(VPK))
    ap.add_argument("--out", default=str(OUT), help="output folder")
    ap.add_argument("--no-restore", action="store_true", help="no save, no second boot")
    ap.add_argument(
        "--env", action="append", default=[], help="NAME=VALUE for env.txt (repeatable)"
    )
    ap.add_argument("--keep-card", action="store_true", help="keep the memory card and settings")
    ap.add_argument("--timeout", type=int, default=2400, help="Vita3K's time limit, seconds")
    ap.add_argument(
        "--intro-timeout",
        type=int,
        default=1200,
        help="seconds for the new game's intro to reach a playable area",
    )
    args = ap.parse_args()
    sys.exit(0 if run(args) else 1)
