"""Check the Vita runtime's audio, input and saves in Vita3K (docs/vita/README.md, "Audio, input and
saves").

    python3 vita/scripts/vita-platform.py audio   # the title's audio against the desktop's
    python3 vita/scripts/vita-platform.py input   # injected pad input moves Jak at training-start
    python3 vita/scripts/vita-platform.py save    # a save survives a restart and loads
    python3 vita/scripts/vita-platform.py all

Needs the runtime (mise run vita:runtime) and its data bundle (vita-data.py) on the memory card of
the Vita3K state folder ($OG_VITA3K_STATE, default $VITA3K_HOME/home-runtime); audio also needs
the desktop's gk (mise run desktop:build). Results go to out/vita/platform/.

audio: boots the desktop's gk (twice, for a baseline) and the Vita runtime without a display at 60
frames a second (--headless-fps 60, so the title's intro plays at its speed), each with
--audio-dump (the mixer's output as a WAV, and the sounds it starts), for --seconds from boot, and
compares them with audio-compare.py, aligned on the title's music.
input: starts play at training-start, holds the left stick forward through the command channel's
`pad`, and checks that Jak moved (`pos`) and that he jumps with x.
save: starts play at village1-hut, saves to slot 1 (auto-save-command 'save), stops Vita3K,
checks the PS2 save folder on the memory card, boots again, loads the save from the title
(auto-save-command 'restore), and checks that the game is back in village1.
"""

import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import vita_session

ROOT = vita_session.ROOT
OUT = ROOT / "out/vita/platform"
TITLE = r"GAMEPLAY: enter title"
SAVE_FOLDER = "memcards/Mcd001.ps2/BASCUS-97124AYBABTU!"


def set_args(extra: str | None):
    """args.txt: the default command line plus extra runtime arguments, or the defaults."""
    f = vita_session.data_dir() / "args.txt"
    if extra:
        f.write_text("+ " + extra + "\n")
    else:
        f.unlink(missing_ok=True)


def desktop_gk() -> pathlib.Path:
    for p in (ROOT / "build/Release/bin/game/gk", ROOT / "build/Release/bin/gk"):
        if p.exists():
            return p
    sys.exit("error: no desktop gk: run mise run desktop:build")


def desktop_dump(out: pathlib.Path, name: str, seconds: int):
    """Boots the desktop's gk without a display, settings in a folder of its own, and dumps
    its audio to <out>/<name>.wav for `seconds` from boot."""
    with tempfile.TemporaryDirectory(prefix="og-audio-") as tmp:
        print(f"desktop ({name}): {seconds} s from boot")
        log_path = out / f"{name}-gk.log"
        with open(log_path, "w") as log:
            gk = subprocess.Popen(
                [
                    str(desktop_gk()),
                    "--no-display",
                    "-g",
                    "jak1",
                    "--config-path",
                    tmp,
                    "--headless-fps",
                    "60",
                    "--audio-dump",
                    str(out / f"{name}.wav"),
                    "--audio-dump-seconds",
                    str(seconds),
                    "--",
                    "-boot",
                    "-fakeiso",
                ],
                stdout=log,
                stderr=subprocess.STDOUT,
            )
            end = time.monotonic() + seconds + 60
            while time.monotonic() < end and gk.poll() is None:
                text = log_path.read_text(errors="replace")
                if "audio dump: " in text and " s in " in text:
                    break
                time.sleep(1)
            gk.terminate()
            gk.wait()


def compare(out: pathlib.Path, a: str, b: str, seconds: int) -> dict:
    """audio-compare.py's report for <out>/<a>.wav against <out>/<b>.wav."""
    report = out / f"{a}-vs-{b}.json"
    print(f"--- {a} against {b}")
    subprocess.run(
        [
            "uv",
            "run",
            "--no-project",
            "--with",
            "numpy==2.3.5",
            "python",
            str(ROOT / "vita/scripts/audio-compare.py"),
            str(out / f"{a}.wav"),
            str(out / f"{b}.wav"),
            "--seconds",
            str(seconds),
            "--json",
            str(report),
        ],
        check=False,
    )
    return json.loads(report.read_text()) if report.exists() else {}


def check_audio(args) -> bool:
    out = OUT / "audio"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    seconds = args.seconds
    # two desktop runs: how far apart two runs of the same build are (the title's ambient sounds
    # play at random times)
    desktop_dump(out, "desktop", seconds)
    desktop_dump(out, "desktop2", seconds)

    print(f"Vita3K: {seconds} s from boot")
    set_args(
        "--headless-fps 60 --audio-dump ux0:data/opengoal/log/audio.wav "
        f"--audio-dump-seconds {seconds}"
    )
    data = vita_session.data_dir()
    for f in ("log/audio.wav", "log/audio.events.txt"):
        (data / f).unlink(missing_ok=True)
    try:
        with vita_session.Session(out / "vita3k", timeout=seconds * 4 + 120) as s:
            if s.wait_log(TITLE, 120):
                print(f"{s.elapsed():.0f} s: {TITLE}")
            done = s.wait_log(r"audio dump: \d+ s in", seconds * 4)
            print(f"{s.elapsed():.0f} s: dump {'done' if done else 'not done'}")
    finally:
        set_args(None)
    for f in ("audio.wav", "audio.events.txt"):
        if (data / "log" / f).exists():
            shutil.copy2(data / "log" / f, out / f.replace("audio", "vita"))
    if not (out / "vita.wav").exists():
        print("FAIL: the Vita runtime wrote no audio dump")
        return False
    with open(out / "vita3k" / "jak1.log", errors="replace") as f:
        lines = [line for line in f if "989snd" in line or "audio dump" in line]
    print("".join(lines[:5]), end="")
    baseline = compare(out, "desktop", "desktop2", args.compare_seconds)
    report = compare(out, "desktop", "vita", args.compare_seconds)
    keys = (
        "rms_a_dbfs",
        "rms_b_dbfs",
        "long_term_spectrum_corr",
        "long_term_spectrum_mean_diff_db",
        "spectrum_corr",
        "sounds_b",
        "sounds_matched",
    )
    print("--- summary (desktop against desktop2 | against the Vita)")
    for k in keys:
        print(f"{k}: {baseline.get(k)} | {report.get(k)}")
    ok = (
        bool(report)
        and report["rms_b_dbfs"] > -90
        and report["long_term_spectrum_corr"] >= args.min_ltas
        and report["sounds_b"] > 0
        and abs(report["rms_a_dbfs"] - report["rms_b_dbfs"]) <= 6
    )
    print(("OK" if ok else "FAIL") + f": audio, results in {out.relative_to(ROOT)}")
    return ok


def play_at(s: vita_session.Session, place: str, level: str) -> str:
    """Starts play at a continue point, and waits for Jak to stand in that level."""
    if not s.wait_log(TITLE, 180):
        return "error no title"
    print(f"{s.elapsed():.0f} s: {TITLE}")
    # the command channel answers "busy" while the title still loads a level
    end = time.monotonic() + 120
    while True:
        r = s.command("start " + place, 60)
        if not r.startswith("busy") or time.monotonic() > end:
            break
        time.sleep(1)
    print(f"{s.elapsed():.0f} s: start {place}: {r}")
    result = s.wait_command(
        "level", rf"symbol {level} target-state #x[0-9a-f]+ symbol target-stance", 180
    )
    print(f"{s.elapsed():.0f} s: {result}")
    if "target-stance" not in result:
        # what the game is waiting for
        print(s.command("levels"))
        f0 = s.command("frames")
        time.sleep(2)
        print(f"{f0}, then {s.command('frames')}")
        (s.out / "ps.txt").write_text(s.command("ps"))
    return result


def pos(s: vita_session.Session):
    """Jak's position in meters."""
    r = s.command("pos")
    m = re.match(r"ok pos (\S+) (\S+) (\S+)", r)
    return tuple(float(v) for v in m.groups()) if m else None


def check_input(args) -> bool:
    out = OUT / "input"
    shutil.rmtree(out, ignore_errors=True)
    set_args(None)
    with vita_session.Session(out / "vita3k", timeout=600) as s:
        level = play_at(s, "training-start", "training")
        if "target-stance" not in level:
            print("FAIL: training-start not reached")
            return False
        # let Jak land and the level settle
        time.sleep(5)
        f0, t0 = s.command("frames"), time.monotonic()
        time.sleep(5)
        f1, t1 = s.command("frames"), time.monotonic()
        fps = (int(f1.split()[-1]) - int(f0.split()[-1])) / (t1 - t0)
        print(f"game frames: {fps:.1f} a second in Vita3K")
        p0 = pos(s)
        print(f"before: {p0}")
        print(s.command("pad - 128 0 for 120"))  # left stick forward, 2 s
        time.sleep(4)
        p1 = pos(s)
        print(f"after the stick: {p1}")
        moved = (
            ((p1[0] - p0[0]) ** 2 + (p1[2] - p0[2]) ** 2) ** 0.5 if p0 and p1 else 0.0
        )
        print(f"moved {moved:.2f} m on the ground")
        time.sleep(1)
        p2 = pos(s)
        # jump: x held for 30 frames, Jak's height and states recorded every frame
        print(s.command("track 240"))
        print(s.command("pad x for 30"))
        time.sleep(3)
        tracked = s.command("tracked")
        print(tracked)
        m = re.match(r"ok tracked (\d+) frames y (\S+) (\S+) states (\S+)", tracked)
        rise = float(m.group(3)) - p2[1] if m and p2 else 0.0
        jumped = bool(m) and "target-jump" in m.group(4).split(",")
        print(f"jump: rose {rise:.2f} m, {'in' if jumped else 'no'} target-jump")
        state = s.command("level")
        print(state)
    ok = moved > 2.0 and rise > 0.5 and jumped
    print(("OK" if ok else "FAIL") + f": input, results in {out.relative_to(ROOT)}")
    return ok


def folder_files(folder: pathlib.Path) -> dict:
    if not folder.exists():
        return {}
    return {
        f.name: (f.stat().st_size, hashlib.sha256(f.read_bytes()).hexdigest()[:16])
        for f in sorted(folder.iterdir())
    }


def check_save(args) -> bool:
    out = OUT / "save"
    shutil.rmtree(out, ignore_errors=True)
    set_args(None)
    data = vita_session.data_dir()
    folder = data / SAVE_FOLDER
    if args.fresh_card:
        shutil.rmtree(data / "memcards", ignore_errors=True)
    before = folder_files(folder)
    with vita_session.Session(out / "first", timeout=600) as s:
        level = play_at(s, "village1-hut", "village1")
        if "target-stance" not in level:
            print("FAIL: village1-hut not reached")
            return False
        time.sleep(3)
        print("save:", s.command("call auto-save-command 'save 0 0 *default-pool*"))
        end = time.monotonic() + 60
        while time.monotonic() < end:
            if folder_files(folder).get("bank0.bin") != before.get("bank0.bin") or (
                folder_files(folder).get("bank1.bin") != before.get("bank1.bin")
            ):
                break
            time.sleep(1)
        time.sleep(3)
        print(s.command("ps").count("\n"), "processes")
    files = folder_files(folder)
    for name, (size, digest) in files.items():
        print(f"  {SAVE_FOLDER}/{name}: {size} bytes {digest}")
    changed = [n for n in files if files[n] != before.get(n)]
    if not any(n.startswith("bank") for n in changed):
        print("FAIL: no bank file written")
        return False
    with vita_session.Session(out / "second", timeout=600) as s:
        if not s.wait_log(TITLE, 180):
            print("FAIL: no title after the restart")
            return False
        print(f"{s.elapsed():.0f} s: {TITLE}")
        print(f"level at the title: {s.command('level')}")
        time.sleep(2)
        print(
            "restore:", s.command("call auto-save-command 'restore 0 0 *default-pool*")
        )
        result = s.wait_command(
            "level", r"symbol village1 target-state #x[0-9a-f]+ symbol target-", 180
        )
        print(f"{s.elapsed():.0f} s: {result}")
        log = s.log()
    errors = re.findall(r".*auto-save.*error.*|.*\[MC\].*", log)
    for e in errors[:5]:
        print(f"jak1.log: {e}")
    ok = "village1" in result and "target-" in result
    print(("OK" if ok else "FAIL") + f": save, results in {out.relative_to(ROOT)}")
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("check", choices=["audio", "input", "save", "all"])
    ap.add_argument("--seconds", type=int, default=45, help="audio: dump length")
    ap.add_argument(
        "--compare-seconds", type=int, default=30, help="audio: compared from the music"
    )
    ap.add_argument(
        "--min-ltas",
        type=float,
        default=0.95,
        help="audio: lowest long-term spectrum correlation that passes",
    )
    ap.add_argument(
        "--fresh-card",
        action="store_true",
        help="save: start from an empty memory card",
    )
    args = ap.parse_args()
    checks = {"audio": check_audio, "input": check_input, "save": check_save}
    names = list(checks) if args.check == "all" else [args.check]
    results = {}
    for name in names:
        print(f"=== {name}")
        results[name] = checks[name](args)
    print(" ".join(f"{n}: {'OK' if ok else 'FAIL'}" for n, ok in results.items()))
    return 0 if all(results.values()) else 1


if __name__ == "__main__":
    sys.stdout.reconfigure(line_buffering=True)
    sys.exit(main())
