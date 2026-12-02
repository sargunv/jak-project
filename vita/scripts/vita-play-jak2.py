"""Play Jak 2 on the Vita runtime in Vita3K from boot into the prison, with the display and sound.

Runs out/build/Release-vita-jak2/game/opengoal.vpk (mise run vita:runtime --game jak2) with its
data bundle (mise run vita:data --game jak2) as a player would, with pad input sent through the
command channel (game/vita/vita_commands.cpp: `pad` for buttons, `ctrl` for the left stick, which
Jak 2 reads through the Vita's controls), not in deterministic mode:

1. boot to the title and wait for its menu ("Press the Start Button", title-control's `wait`);
2. start, New Game, the first file: the game makes the save and starts the intro;
3. the intro's four scenes play (Samos' hut, the rift, Haven City's square, the prison) until
   Jak stands in the prison, the first place the player moves him; the game's notice about the
   save icon is closed with x;
4. in the prison: the left stick back (Jak walks), then x (a jump), checked by his position and
   states;
5. a save to the first file through the game's own save (auto-save-user, as the pause menu's
   save);
6. a second boot: start, Load Game, the first file, until Jak stands in the prison again.

Screenshots of Vita3K's window at each step, the game's log, and the sound mixer's output
(--audio-dump: a WAV and the sounds started) go to out/vita/play-jak2/. The check fails when a step
doesn't happen, when a phase is silent, on OpenGL errors, or on calls to code that isn't there.

    python3 vita/scripts/vita-play-jak2.py [--keep-card] [--vpk PATH]

Each run starts from an empty memory card and default settings unless --keep-card. Its own Vita3K
state is $OG_VITA3K_STATE (vita_session.py), as vita-play.py's.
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
OUT = ROOT / "out/vita/play-jak2"
VPK = ROOT / "out/build/Release-vita-jak2/game/opengoal.vpk"
SAVE_FOLDER = "memcards/Mcd001.ps2/BASCUS-97265AYBABTU!"  # Jak 2's saves, as on a PS2 card
ARGS = "args-jak2.txt"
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
        """Waits until the pause/title menu (the progress process) has slid in and takes input
        (its state idle): a button pressed while it comes in is lost."""
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.s.alive():
            m = re.search(r"state \S+ (?:symbol )?(\S+)", self.cmd("where progress"))
            if m and m.group(1) == "idle":
                self.wait_frames(20)
                return True
            time.sleep(0.5)
        return False

    def menu_option(self) -> int:
        """The menu's highlighted line (progress's option-index, all-types.gc offset 208)."""
        m = re.search(r"words #x([0-9a-f]+)", self.cmd("peek progress 208 1"))
        return int(m.group(1), 16) if m else -1

    def wait_title_menu(self, timeout: float) -> bool:
        """The title's "Press the Start Button" (its intro scene skipped with start if it plays)."""
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.s.alive():
            state = self.title_state()
            if state == "wait":
                return True
            time.sleep(2)
        return False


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
        out / "vita3k", timeout=args.timeout, vpk=vpk, screenshots=True, game="jak2"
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
            out / "vita3k-restore", timeout=900, vpk=vpk, screenshots=True, game="jak2"
        ) as s2:
            restored = Play(s2)
            restore(restored)
            s2.stop()
        p.failures += restored.failures
        play1.name_shots(out / "vita3k-restore", restored, out)
    elif not p.saved and not p.failures:
        p.failures.append("no save in the prison")
    for run_dir in ("vita3k", "vita3k-restore"):
        path = out / run_dir / "jak2.log"
        log = path.read_text(errors="replace") if path.exists() else ""
        gl_errors = re.findall(r".*\[vita\] OpenGL error.*", log)
        print(f"{run_dir}: OpenGL errors: {len(gl_errors)}")
        if gl_errors:
            p.failures.append(f"{len(gl_errors)} OpenGL errors in {run_dir}")
        for bad in re.findall(
            r".*(?:has overrun heap|\[vita\] call to .* without native code|"
            r"Exception thrown from graphics loop).*",
            log,
        )[:5]:
            p.failures.append(bad)
        # Invalid accesses while the game runs. Session.stop() ends Vita3K with SIGTERM, and Vita3K
        # unmaps the game's memory while its threads (the EE worker's sleep loop) still run: reads
        # after "Shutting down game" are that teardown, not the game, and are only reported.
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
        print(
            f"  {len(re.findall(r'^[0-9.]+ play ', events, re.MULTILINE))} sounds started, "
            f"{len(re.findall(r'^[0-9.]+ stream ', events, re.MULTILINE))} streams"
        )
    else:
        p.failures.append("no audio dump")
    folder = data / SAVE_FOLDER
    saves = sorted(f.name for f in folder.glob("*")) if folder.exists() else []
    print(f"memory card: {', '.join(saves) or 'nothing'}")
    for f in p.failures:
        print(f"FAIL: {f}")
    print("OK" if not p.failures else "FAILED")
    return not p.failures


def read_banks(data: pathlib.Path) -> list[bytes]:
    return [
        b.read_bytes() if b.exists() else b""
        for b in sorted((data / SAVE_FOLDER).glob("bank*.bin"))
    ]


def play(p: Play, args):
    s = p.s
    # 1. the title
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("no title screen")
        return
    p.mark("title")
    if not p.wait_title_menu(300):
        p.fail(f"the title never shows its menu ({p.title_state()})")
        return
    p.say("title: press start")
    p.wait_frames(60)
    p.shot("title")

    # 2. New Game, the first file
    p.mark("menu")
    p.press("start", wait=20)
    if not p.menu_open() or not p.menu_ready():
        p.fail("start didn't open the menu")
        return
    p.shot("menu")
    before = read_banks(s.data)
    p.press("x", wait=20)  # New Game
    if not p.menu_ready():
        p.fail("New Game didn't show the files")
        return
    p.shot("new-game-files")
    # the first file: empty, so the game saves there
    presses = 0
    while p.level()[0] == "title":
        if presses == 4:
            p.fail("New Game and the first file didn't start the intro")
            return
        if presses:
            p.menu_ready(10)
        p.press("x", wait=90)
        presses += 1
    p.say(f"new game in the first file ({presses} presses of x)")

    # 3. the intro, to the prison
    p.mark("intro")
    end = time.monotonic() + args.intro_timeout
    shots, next_shot = 0, time.monotonic() + 20
    seen: list[str] = []
    lev, state = "#f", "#f"
    notice = False
    steady = 0
    while time.monotonic() < end and s.alive() and steady < 3:
        lev, state = p.level()
        if not seen or seen[-1] != lev:
            seen.append(lev)
        if lev == "prison" and p.menu_open(0):
            # "When the following icon appears, your progress is being saved": Continue
            if not notice:
                p.shot("save-notice")
                notice = True
            p.press("x", wait=30)
            continue
        steady = steady + 1 if lev == "prison" and IN_PLAY.match(state) else 0
        if time.monotonic() > next_shot and shots < 10:
            shots += 1
            p.shot(f"intro-{shots}")
            next_shot = time.monotonic() + 25
        time.sleep(2)
    if steady < 3:
        p.fail(f"no prison after the intro (level {lev}, {state}; saw {seen})")
        return
    p.say(f"prison: {state} (levels on the way: {', '.join(seen)})")
    p.say("the new game's save: " + ("written" if read_banks(s.data) != before else "none"))

    # 4. the prison: walk, jump
    p.mark("prison")
    p.wait_frames(60)
    p.shot("prison")
    start = p.pos()
    p.ctrl_stick(128, 255, 40)  # back, toward the camera (ahead of him is a pit)
    after = p.pos()
    moved = math.dist((start[0], start[2]), (after[0], after[2])) if start and after else 0
    p.say(f"stick back 40 frames: moved {moved:.1f} m")
    if moved < 2:
        p.fail(f"Jak didn't walk ({moved:.1f} m)")
    p.shot("prison-walked")
    p.cmd("track 60")
    p.press("x", frames=10, wait=55)
    m = re.search(r"y (\S+) (\S+) states (\S+)", p.cmd("tracked"))
    if m:
        p.say(f"x: height {float(m.group(2)) - float(m.group(1)):.2f} m, states {m.group(3)}")
        if "target-jump" not in m.group(3):
            p.fail("x didn't jump")
    p.wait_frames(300)  # the prison's sound
    p.mark("end")

    # 5. the save
    before = read_banks(s.data)
    p.say("save: " + p.cmd("call auto-save-user"))
    end = time.monotonic() + 60
    while time.monotonic() < end and s.alive() and read_banks(s.data) == before:
        time.sleep(1)
    time.sleep(3)  # the rest of the save
    p.saved = read_banks(s.data) != before
    p.say("saved in the prison" if p.saved else "FAIL: the save wrote no bank")
    p.shot("saved")


def restore(p: Play):
    """6. Boots again and loads the save from the title's menu: Load Game, the first file."""
    s = p.s
    if not s.wait_log(r"GAMEPLAY: enter title", 300):
        p.fail("restore: no title screen")
        return
    if not p.wait_title_menu(300):
        p.fail(f"restore: the title never shows its menu ({p.title_state()})")
        return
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
        if p.level()[0] != "title":
            break
        p.menu_ready(10)
    end = time.monotonic() + 300
    steady = 0
    lev, state = "#f", "#f"
    while time.monotonic() < end and s.alive() and steady < 3:
        lev, state = p.level()
        steady = steady + 1 if lev == "prison" and IN_PLAY.match(state) else 0
        time.sleep(2)
    if steady < 3:
        p.fail(f"restore: the save didn't load into the prison (level {lev}, {state})")
        return
    pos = p.pos()
    p.say(f"restored: prison at {pos[0]:.1f} {pos[1]:.1f} {pos[2]:.1f}, {state}")
    p.wait_frames(60)
    p.shot("restored")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--vpk", default=str(VPK))
    ap.add_argument("--out", default=str(OUT), help="output folder")
    ap.add_argument("--no-restore", action="store_true", help="don't boot again to load the save")
    ap.add_argument(
        "--env", action="append", default=[], help="NAME=VALUE for env.txt (repeatable)"
    )
    ap.add_argument("--keep-card", action="store_true", help="keep the memory card and settings")
    ap.add_argument("--timeout", type=int, default=2400, help="Vita3K's time limit, seconds")
    ap.add_argument(
        "--intro-timeout",
        type=int,
        default=900,
        help="seconds for the new game's intro to reach the prison",
    )
    args = ap.parse_args()
    sys.exit(0 if run(args) else 1)
