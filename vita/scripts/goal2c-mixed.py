"""Translate Jak 1 files to C with goal2c and check them inside the desktop game, in mixed mode.

Mixed mode runs the real game with some objects' functions swapped for their C translation,
loaded from a shared library, and the rest in goalc's code. The check boots the game twice without
a display, in deterministic mode: once with goalc's code only and once in mixed mode. Both runs
jump to a continue point and stand there, and the runtime hashes the DMA chain the game sends to
the renderer each frame. Every frame's hash must match between the runs. The C code comes from
goal2c (goalc/c_backend), from jak-vita; see docs/vita/README.md.

Steps, all by default (run them one at a time with --steps):

- translate: compile the game ((mi)), then translate each object's source with
  (asm-file <src> :goal2c out/goal2c/jak1/<obj>.c). goalc also writes the object it generated
  next to the C (<obj>.c.o): it must be the game's out/jak1/obj/<obj>.o byte for byte, or the C
  file is set aside (<obj>.c.mismatch) and that object stays in goalc's code.
- lib: build the C into out/goal2c/jak1/libgoal2c_jak1.<dylib|so>.
  With --llvm, translate to LLVM IR too (:goal2ll) and build each object from its IR instead
  (<obj>-mixed.ll, see goalc/c_backend/LLVMBackend.h).
- check: the two runs, with GOAL2C_FINGERPRINT=1 and GOAL2C_JUMP=<place>, compared over --seconds
  of game time after the jump (60 frames a second).

    python3 vita/scripts/goal2c-mixed.py [--objs engine/math] [--jump beach-start] [--seconds 60]

Exit status: 0 when every step passed. Logs go to out/goal2c/jak1/check/.
"""

import argparse
import json
import os
import pathlib
import platform
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out" / "goal2c" / "jak1"
BIN = ROOT / "build" / "Release" / "bin"
LIB = OUT / ("libgoal2c_jak1.dylib" if platform.system() == "Darwin" else "libgoal2c_jak1.so")
FINGERPRINT = re.compile(r"\[fingerprint\] (\d+) ([0-9a-f]+) strict ([0-9a-f]+)")
JUMP = re.compile(r"\[jump\] frame (\d+)")
REPLACED = re.compile(
    r"\[goal2c\] ([^:]+): (\d+) functions in C .*?, (\d+) stay.*?\((\d+) write pp\)"
)
FATAL = re.compile(r"\[die\]|\[goal2c\] signal|Segmentation fault|SIGSEGV|unhandled exception")


def objects(selectors: list[str]) -> list[tuple[str, str]]:
    """(object, source) in build order for each folder (engine/math) or object name given."""
    table = json.loads((ROOT / "goal_src/jak1/build/all_objs.json").read_text())
    found = []
    for name, _, version, _, folder in table:
        if version != 3:
            continue
        if any(sel in (name, folder) or folder.startswith(sel + "/") for sel in selectors):
            src = f"goal_src/jak1/{folder}/{name}.gc"
            if (ROOT / src).exists():
                found.append((name, src))
    return found


def translate(objs: list[tuple[str, str]], llvm: bool) -> bool:
    OUT.mkdir(parents=True, exist_ok=True)
    # the library gets every .c here: start from the objects asked for
    for pattern in ("*.c", "*.c.o", "*.c.mismatch", "*.ll", "*.ll.o", "*.host.o"):
        for old in OUT.glob(pattern):
            old.unlink()
    forms = ["(mi)"]
    for obj, src in objs:
        out = f"{OUT.relative_to(ROOT)}/{obj}"
        ll = f' :goal2ll "{out}.ll"' if llvm else ""
        forms.append(f'(asm-file "{src}" :goal2c "{out}.c"{ll})')
    cmd = [
        str(BIN / "goalc/goalc"),
        "-g",
        "jak1",
        "--proj-path",
        str(ROOT),
        "--disable-ansi",
    ]
    cmd += ["-c", "(begin " + " ".join(forms) + ")"]
    log = OUT / "check" / "translate.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    with open(log, "w") as f:
        r = subprocess.run(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT)
    text = log.read_text(errors="replace")
    if r.returncode != 0:
        print(f"translate: goalc failed (exit {r.returncode}), see {log}")
        return False
    same = 0
    for obj, _ in objs:
        c, ours, game = (
            OUT / f"{obj}.c",
            OUT / f"{obj}.c.o",
            ROOT / "out/jak1/obj" / f"{obj}.o",
        )
        if not c.exists():
            print(f"translate: {obj}: no C written, see {log}")
            return False
        if not game.exists() or ours.read_bytes() != game.read_bytes():
            c.rename(c.with_suffix(".c.mismatch"))
            print(f"translate: {obj}: goalc's object differs from the game's, left out")
        else:
            same += 1
    done = re.findall(r"\[goal2c\] (\S+): (\d+) functions translated, (\d+) not", text)
    total = sum(int(t) for _, t, _ in done)
    skipped = sum(int(s) for _, _, s in done)
    print(f"translate: {same} of {len(objs)} objects, {total} functions in C, {skipped} not")
    for line in re.findall(r"\[goal2c\]   not translated: (.*)", text):
        print(f"  not translated: {line}")
    return same > 0


def build_lib(llvm: bool) -> bool:
    cmd = [sys.executable, str(ROOT / "goalc/c_backend/tools/build_pc_lib.py")]
    cmd += ["--dir", str(OUT), "--out", str(LIB)] + (["--llvm"] if llvm else [])
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        print("lib: failed")
        return False
    for line in r.stdout.splitlines():
        if "from LLVM IR" in line:
            print("lib: " + line.removeprefix("[goal2c] "))
    print(f"lib: {LIB.relative_to(ROOT)}")
    return True


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def start_gk(log: pathlib.Path, env_extra: dict[str, str]) -> tuple[subprocess.Popen, str]:
    config = tempfile.mkdtemp(prefix="goal2c-check-")
    cmd = [str(BIN / "game/gk"), "--disable-ansi", "--no-display", "--game", "jak1"]
    cmd += [f"--port={free_port()}", "--proj-path", str(ROOT), "--config-path", config]
    cmd += ["--", "-boot", "-fakeiso"]  # no -debug: debug text changes every frame
    env = {k: v for k, v in os.environ.items() if not k.startswith("GOAL2C_")}
    env.update(env_extra)
    with open(log, "w") as f:
        p = subprocess.Popen(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, env=env)
    return p, config


def frames(log: pathlib.Path) -> tuple[list[tuple[str, str]], int | None]:
    text = log.read_text(errors="replace")
    fps = [(h, s) for _, h, s in FINGERPRINT.findall(text)]
    jump = JUMP.search(text)
    return fps, int(jump.group(1)) if jump else None


def check(jump: str, seconds: float, timeout: float, replay: str, twice: bool) -> bool:
    logs = OUT / "check"
    logs.mkdir(parents=True, exist_ok=True)
    common = {"GOAL2C_FINGERPRINT": "1", "GOAL2C_JUMP": jump}
    if replay:
        common["GOAL2C_REPLAY"] = str(pathlib.Path(replay).resolve())
    runs = {
        "goalc": logs / f"{jump}-goalc.log",
        "mixed": logs / f"{jump}-mixed.log",
    }
    procs = {
        "goalc": start_gk(runs["goalc"], common),
        "mixed": start_gk(runs["mixed"], common if twice else {**common, "GOAL2C_LIB": str(LIB)}),
    }
    need = int(seconds * 60)
    start = time.monotonic()
    try:
        while time.monotonic() - start < timeout:
            time.sleep(1)
            enough = []
            for name in procs:
                fps, at = frames(runs[name])
                enough.append(at is not None and len(fps) > at + need)
            if all(enough) or any(p.poll() is not None for p, _ in procs.values()):
                break
    finally:
        for p, config in procs.values():
            if p.poll() is None:
                p.kill()
                p.wait()
            shutil.rmtree(config, ignore_errors=True)
    took = time.monotonic() - start
    ok = True
    (a, ja), (b, jb) = frames(runs["goalc"]), frames(runs["mixed"])
    for name, log in runs.items():
        text = log.read_text(errors="replace")
        if FATAL.search(text):
            print(f"check: {name} run crashed: {FATAL.search(text).group(0)} (see {log})")
            ok = False
    mixed_text = runs["mixed"].read_text(errors="replace")
    replaced = REPLACED.findall(mixed_text)
    in_c = sum(int(n) for _, n, _, _ in replaced)
    kept = sum(int(k) for _, _, k, _ in replaced)
    pp = sum(int(w) for _, _, _, w in replaced)
    print(
        f"check: mixed mode ran {in_c} functions in C from {len(replaced)} objects; {kept} stayed"
        f" in goalc's code: {pp} write pp, the rest are in the debug segment (-debug only)"
    )
    for warn in re.findall(r"\[goal2c\] .*differs from the translated one.*", mixed_text):
        print(f"  {warn}")
    if ja is None or jb is None or ja != jb:
        print(f"check: jump to {jump} at frame {ja} (goalc) and {jb} (mixed)")
        return False
    n = min(len(a), len(b))
    first = next((i for i in range(n) if a[i][0] != b[i][0]), None)
    strict = sum(1 for i in range(n) if a[i][1] != b[i][1])
    after = n - ja
    print(
        f"check: {len(a)} frames (goalc) and {len(b)} (mixed) in {took:.0f} s, jump to {jump} at "
        f"frame {ja}, {n} compared ({after / 60:.1f} s of game time after the jump)"
    )
    print(f"  frames whose strict hash (with fields the hardware ignores) differs: {strict}")
    if first is not None:
        print(f"check: FAIL, frame {first} differs: goalc {a[first][0]}, mixed {b[first][0]}")
        print(f"  logs: {runs['goalc']} {runs['mixed']}")
        return False
    if after < need:
        print(f"check: FAIL, only {after} frames after the jump, {need} needed")
        return False
    if in_c == 0 and not twice:
        print("check: FAIL, no function ran in C")
        return False
    print("check: ok" if ok else "check: FAIL")
    return ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--objs", nargs="+", default=["engine/math"], help="folders or objects")
    ap.add_argument("--steps", nargs="+", default=["translate", "lib", "check"])
    ap.add_argument("--jump", default="beach-start", help="continue point (level-info.gc)")
    ap.add_argument("--seconds", type=float, default=60, help="game time to compare after it")
    ap.add_argument("--timeout", type=float, default=300, help="real seconds for the runs")
    ap.add_argument(
        "--replay",
        default=str(ROOT / "vita/scripts/goal2c-route.txt"),
        help="pad script played after the jump ('' for none: the player stands still)",
    )
    ap.add_argument(
        "--twice",
        action="store_true",
        help="compare two runs of goalc's code instead, to check that the runs are deterministic",
    )
    ap.add_argument(
        "--llvm",
        action="store_true",
        help="run goal2c's LLVM IR instead of its C (translated with :goal2ll, built with cc)",
    )
    args = ap.parse_args()
    if "translate" in args.steps:
        objs = objects(args.objs)
        if not objs:
            print(f"translate: no objects for {args.objs}")
            return 1
        if not translate(objs, args.llvm):
            return 1
    if "lib" in args.steps and not build_lib(args.llvm):
        return 1
    if "check" in args.steps and not check(
        args.jump, args.seconds, args.timeout, args.replay, args.twice
    ):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
