"""Boot the Vita runtime in Vita3K once per continue point, jump there and play the pad route.

For Jak 2, whose command channel isn't there yet (vita:suite starts Jak 1's places through it in
one session): each place is a boot of its own, in deterministic mode (GOAL2C_FINGERPRINT) with
GOAL2C_JUMP=<place>, playing vita/scripts/goal2c-route.txt after the jump as the desktop suite
does (GOAL2C_REPLAY, the route copied into the data bundle). A place passes when the log shows
the player entering the place's level and --frames frames after the boot, with no call to a
function without native code and no assertion.

    python3 vita/scripts/vita-jumps.py --game jak2 [--frames 2400] [place...]

Without places it runs every place of the desktop suite (goal2c-mixed.py's JAK2_SUITE_PLACES).
The state folder is $OG_VITA3K_STATE, with the bundle (vita:data --game jak2). Logs go to
out/vita/jumps/<place>.log.
"""

import argparse
import importlib.util
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out/vita/jumps"


def suite_places(game: str) -> list[str]:
    spec = importlib.util.spec_from_file_location("mixed", ROOT / "vita/scripts/goal2c-mixed.py")
    mixed = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mixed)
    return list(mixed.JAK2_SUITE_PLACES if game == "jak2" else mixed.SUITE_PLACES)


def place_levels(game: str) -> dict[str, str]:
    """continue point -> its level (level-info.gc)."""
    text = (ROOT / f"goal_src/{game}/engine/level/level-info.gc").read_text()
    found = re.findall(r"\(new 'static 'continue-point\s*:name \"([^\"]+)\"\s*:level '(\S+)", text)
    return dict(found)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("places", nargs="*")
    ap.add_argument("--game", choices=["jak2"], default="jak2")
    ap.add_argument("--frames", type=int, default=2400, help="frames from boot to run")
    ap.add_argument("--timeout", type=int, default=240, help="seconds for each boot")
    args = ap.parse_args()
    state = os.environ.get("OG_VITA3K_STATE")
    if not state:
        sys.exit("error: set OG_VITA3K_STATE to the Vita3K state folder with the data bundle")
    data = pathlib.Path(state) / "Library/Application Support/Vita3K/Vita3K/fs/ux0/data/opengoal"
    shutil.copy2(ROOT / "vita/scripts/goal2c-route.txt", data / "goal2c-route.txt")
    levels = place_levels(args.game)
    places = args.places or suite_places(args.game)
    OUT.mkdir(parents=True, exist_ok=True)
    failed = []
    start = time.monotonic()
    for place in places:
        level = levels.get(place, place.rsplit("-", 1)[0])
        cmd = [sys.executable, str(ROOT / "vita/scripts/vita-boot.py"), "--game", args.game]
        cmd += ["--no-display", "--timeout", str(args.timeout)]
        cmd += ["--env", "GOAL2C_FINGERPRINT=1", "--env", f"GOAL2C_JUMP={place}"]
        cmd += ["--env", "GOAL2C_REPLAY=ux0:data/opengoal/goal2c-route.txt"]
        cmd += ["--expect", rf"\[fingerprint\] {args.frames} "]
        t = time.monotonic()
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        log = ROOT / f"out/vita/run/OGVT00020/{args.game}.log"
        text = log.read_text(errors="replace") if log.exists() else ""
        shutil.copy2(log, OUT / f"{place}.log") if log.exists() else None
        entered = re.search(rf"GAMEPLAY: enter {re.escape(level)}\b", text) is not None
        bad = len(re.findall(r"\[vita\] call to ", text))
        died = re.search(r"\[die\]|Assertion failed", text) is not None
        frames = re.findall(r"\[fingerprint\] (\d+) ", text)
        ok = r.returncode == 0 and entered and not bad and not died
        print(
            f"jumps: {place:24} {'ok  ' if ok else 'FAIL'} level {level}"
            f"{'' if entered else ' (not entered)'}, {frames[-1] if frames else 0} frames,"
            f" {bad} bad calls{', died' if died else ''}, {time.monotonic() - t:.0f} s",
            flush=True,
        )
        if not ok:
            failed.append(place)
    print(
        f"jumps: {len(places) - len(failed)} of {len(places)} passed in "
        f"{time.monotonic() - start:.0f} s" + (f"; failed: {' '.join(failed)}" if failed else "")
    )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
