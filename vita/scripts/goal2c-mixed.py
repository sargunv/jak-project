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
import struct
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out" / "goal2c" / "jak1"
BIN = ROOT / "build" / "Release" / "bin"
LIB = OUT / ("libgoal2c_jak1.dylib" if platform.system() == "Darwin" else "libgoal2c_jak1.so")
FINGERPRINT = re.compile(r"\[fingerprint\] (\d+) ([0-9a-f]+) strict ([0-9a-f]+)")
STATE = re.compile(r"\[state\] (\d+) ([0-9a-f]+) \((\d+) nodes, (\d+) processes")
STATE_NODE = re.compile(r"\[state-(?:node|global)\] (\d+) (.*) ([0-9a-f]{16})")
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


def states(log: pathlib.Path) -> dict[int, str]:
    return {int(f): h for f, h, _, _ in STATE.findall(log.read_text(errors="replace"))}


def run_pair(
    tag: str, env: dict[str, str], lib: bool, until_frames, timeout: float
) -> tuple[dict[str, pathlib.Path], float]:
    """Runs goalc's code and mixed mode (or goalc's twice) side by side until until_frames(name,
    log) is true for both, one of them exits, or timeout. Returns the logs and the time taken."""
    logs = OUT / "check"
    logs.mkdir(parents=True, exist_ok=True)
    runs = {"goalc": logs / f"{tag}-goalc.log", "mixed": logs / f"{tag}-mixed.log"}
    dumps = {n: {"GOAL2C_DUMP_PREFIX": f"{logs}/{tag}-{n}-"} for n in runs}
    procs = {
        "goalc": start_gk(runs["goalc"], {**env, **dumps["goalc"]}),
        "mixed": start_gk(
            runs["mixed"],
            {**env, **dumps["mixed"], **({"GOAL2C_LIB": str(LIB)} if lib else {})},
        ),
    }
    start = time.monotonic()
    try:
        while time.monotonic() - start < timeout:
            time.sleep(1)
            if all(until_frames(n, runs[n]) for n in procs) or any(
                p.poll() is not None for p, _ in procs.values()
            ):
                break
    finally:
        for p, config in procs.values():
            if p.poll() is None:
                p.kill()
                p.wait()
            shutil.rmtree(config, ignore_errors=True)
    return runs, time.monotonic() - start


def word(data: bytes, off: int) -> str:
    """The little-endian 32-bit word at off, in hex."""
    return data[off : off + 4][::-1].hex()


def differing_words(a: bytes, b: bytes) -> list[int]:
    return [o for o in range(0, min(len(a), len(b)), 4) if a[o : o + 4] != b[o : o + 4]]


def load_state_dump(path: pathlib.Path) -> dict[int, tuple[int, bytes]]:
    """A GOAL2C_STATE_DETAIL dump: node tag -> (address, bytes hashed)."""
    data, out, i = path.read_bytes(), {}, 0
    while i + 16 <= len(data):
        tag, addr, size, _ = struct.unpack_from("<4I", data, i)
        out[tag] = (addr, data[i + 16 : i + 16 + size])
        i += 16 + size
    return out


def state_detail(
    jump: str, env: dict[str, str], frames_: list[int], twice: bool, timeout: float
) -> dict[tuple[str, int], int]:
    """Runs both again with GOAL2C_STATE_DETAIL at those frames and prints what differs: the
    nodes, and each differing word as (node type, byte offset in the node). Returns those sites
    with the number of frames each differed in."""
    env = {**env, "GOAL2C_STATE_DETAIL": ",".join(str(f) for f in frames_)}
    last = max(frames_)

    def reached(_name, log):
        return f"[state] {last + 1} " in log.read_text(errors="replace")

    runs, _ = run_pair(f"{jump}-detail", env, not twice, reached, timeout)
    sites: dict[tuple[str, int], int] = {}
    for frame in frames_:
        nodes = {}
        for n in runs:
            nodes[n] = [
                (rest, h)
                for f, rest, h in STATE_NODE.findall(runs[n].read_text(errors="replace"))
                if int(f) == frame
            ]
        a, b = nodes["goalc"], nodes["mixed"]
        dumps = {}
        for n in runs:
            path = OUT / "check" / f"{jump}-detail-{n}-state_{frame}.bin"
            dumps[n] = load_state_dump(path) if path.exists() else {}
        shown = 0
        for i in range(max(len(a), len(b))):
            x = a[i] if i < len(a) else ("-", "-")
            y = b[i] if i < len(b) else ("-", "-")
            if x == y:
                continue
            if x[0] != y[0]:
                print(f"  frame {frame}: node {i + 1} is {x[0]} (goalc), {y[0]} (mixed)")
                break
            kind = x[0].split()[1] if x[0].split()[0].isdigit() else x[0]
            da, db = dumps["goalc"].get(i + 1), dumps["mixed"].get(i + 1)
            offs = []
            if da and db:
                pa, pb = da[1], db[1]
                offs = differing_words(pa, pb)
                for o in offs:
                    sites[(kind, o)] = sites.get((kind, o), 0) + 1
            if shown < 8:
                words = ", ".join(f"+{o:#x} {word(da[1], o)}/{word(db[1], o)}" for o in offs[:4])
                print(f"  frame {frame}: {x[0]}: {len(offs)} words differ: {words}")
                shown += 1
        if shown == 0:
            print(f"  frame {frame}: no node differs in the detail run")
    return sites


def load_dma_dump(path: pathlib.Path) -> list[tuple[int, int, int, bytes]]:
    """A GOAL2C_FINGERPRINT_DUMP file: (transfer, address, VIF tags, data) per transfer."""
    data, out, i = path.read_bytes(), [], 0
    while i + 24 <= len(data):
        idx, addr, size, _ = struct.unpack_from("<4I", data, i)
        (tag,) = struct.unpack_from("<Q", data, i + 16)
        out.append((idx, addr, tag, data[i + 24 : i + 24 + size]))
        i += 24 + size
    return out


def dma_detail(jump: str, env: dict[str, str], frame: int, twice: bool, timeout: float) -> None:
    """Runs both again with GOAL2C_FINGERPRINT_DUMP=frame and prints the transfers that differ
    (unmasked: fields the masked hash leaves out show here too)."""
    env = {**env, "GOAL2C_FINGERPRINT_DUMP": str(frame)}

    def reached(_name, log):
        return f"[fingerprint] {frame + 1} " in log.read_text(errors="replace")

    run_pair(f"{jump}-dma", env, not twice, reached, timeout)
    paths = [OUT / "check" / f"{jump}-dma-{n}-fingerprint_{frame}.bin" for n in ("goalc", "mixed")]
    if not all(p.exists() for p in paths):
        print(f"  dma: no dump of frame {frame}")
        return
    a, b = (load_dma_dump(p) for p in paths)
    shown = 0
    for x, y in zip(a, b, strict=False):
        if x[1:] == y[1:] or shown >= 10:
            continue
        shown += 1
        da, db = x[3], y[3]
        offs = differing_words(da, db)
        words = ", ".join(f"+{o:#x} {word(da, o)}/{word(db, o)}" for o in offs[:4])
        print(
            f"  dma frame {frame}: transfer {x[0]} at {x[1]:#x}/{y[1]:#x}, VIF1 cmd "
            f"{(x[2] >> 56) & 0x7F:#x}, {len(da)}/{len(db)} bytes, {len(offs)} words differ: "
            + words
        )
    print(f"  dma: {len(a)} and {len(b)} transfers, dumps {paths[0]} {paths[1]}")


def check(jump: str, seconds: float, timeout: float, replay: str, twice: bool, state: bool) -> bool:
    common = {"GOAL2C_FINGERPRINT": "1", "GOAL2C_JUMP": jump}
    if state:
        common["GOAL2C_STATE"] = "1"
    if replay:
        common["GOAL2C_REPLAY"] = str(pathlib.Path(replay).resolve())
    need = int(seconds * 60)

    def enough(_name, log):
        fps, at = frames(log)
        return at is not None and len(fps) > at + need

    runs, took = run_pair(jump, common, not twice, enough, timeout)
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
    if state:
        sa, sb = states(runs["goalc"]), states(runs["mixed"])
        common_frames = sorted(set(sa) & set(sb))
        sfirst = next((f for f in common_frames if sa[f] != sb[f]), None)
        if len(common_frames) < n:
            print(f"check: FAIL, game state hashed in {len(common_frames)} frames of {n}")
            ok = False
        elif sfirst is not None:
            print(f"check: FAIL, game state differs from frame {sfirst}")
            state_detail(jump, common, [sfirst], twice, timeout)
            ok = False
        else:
            print(f"  game state: {len(common_frames)} frames, all equal")
    if first is not None:
        print(f"check: FAIL, frame {first} differs: goalc {a[first][0]}, mixed {b[first][0]}")
        print(f"  logs: {runs['goalc']} {runs['mixed']}")
        dma_detail(jump, common, first, twice, timeout)
        return False
    if after < need:
        print(f"check: FAIL, only {after} frames after the jump, {need} needed")
        return False
    if in_c == 0 and not twice:
        print("check: FAIL, no function ran in C")
        return False
    print("check: ok" if ok else "check: FAIL")
    return ok


def first_mismatch(ref: pathlib.Path, log: pathlib.Path, state: bool) -> int | None:
    """The first frame where log's DMA hash (or game state) differs from ref's, if any."""
    (a, _), (b, _) = frames(ref), frames(log)
    n = min(len(a), len(b))
    first = next((i for i in range(n) if a[i][0] != b[i][0]), None)
    if state:
        sa, sb = states(ref), states(log)
        sfirst = next((f for f in sorted(set(sa) & set(sb)) if sa[f] != sb[f]), None)
        if sfirst is not None and (first is None or sfirst < first):
            first = sfirst
    return first


def bisect(jump: str, replay: str, seconds: float, state: bool, timeout: float) -> int:
    """Finds the object whose C makes the run differ, with the other objects in goalc's code
    (GOAL2C_OBJ_GOAL). Assumes one object is enough; says so when it isn't. Compares against the
    goalc log of the last check at that place."""
    ref = OUT / "check" / f"{jump}-goalc.log"
    if not ref.exists():
        print(f"bisect: no {ref}, run the check first")
        return 1
    ref_frames, _ = frames(ref)
    limit = len(ref_frames) - 1
    objs = sorted(p.stem for p in OUT.glob("*.c"))
    env = {"GOAL2C_FINGERPRINT": "1", "GOAL2C_JUMP": jump, "GOAL2C_LIB": str(LIB)}
    if state:
        env["GOAL2C_STATE"] = "1"
    if replay:
        env["GOAL2C_REPLAY"] = str(pathlib.Path(replay).resolve())

    def try_sets(sets: list[list[str]]) -> list[int | None]:
        logs = OUT / "check"
        procs = []
        for i, in_c in enumerate(sets):
            log = logs / f"{jump}-bisect-{i}.log"
            keep = ",".join(o for o in objs if o not in in_c)
            procs.append((start_gk(log, {**env, "GOAL2C_OBJ_GOAL": keep}), log))
        start = time.monotonic()
        results: list[int | None] = [None] * len(sets)
        done = [False] * len(sets)
        try:
            while not all(done) and time.monotonic() - start < timeout:
                time.sleep(1)
                for i, ((p, _), log) in enumerate(procs):
                    if done[i]:
                        continue
                    fm = first_mismatch(ref, log, state)
                    if fm is not None:
                        results[i], done[i] = fm, True
                    elif len(frames(log)[0]) >= limit or p.poll() is not None:
                        done[i] = True
        finally:
            for (p, config), _ in procs:
                if p.poll() is None:
                    p.kill()
                    p.wait()
                shutil.rmtree(config, ignore_errors=True)
        return results

    cand = objs
    print(f"bisect: {len(cand)} objects, compared up to frame {limit}")
    while len(cand) > 1:
        half = len(cand) // 2
        a, b = cand[:half], cand[half:]
        ra, rb = try_sets([a, b])
        print(
            f"  {len(a)} objects: {'differs at ' + str(ra) if ra is not None else 'same'}; "
            f"{len(b)} objects: {'differs at ' + str(rb) if rb is not None else 'same'}"
        )
        if ra is not None and (rb is None or ra <= rb):
            cand = a
        elif rb is not None:
            cand = b
        else:
            print(f"bisect: no half differs alone; it takes objects from both: {' '.join(cand)}")
            return 1
    print(f"bisect: {cand[0]}")
    return 0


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
    ap.add_argument(
        "--no-state",
        action="store_true",
        help="compare only the frames' DMA chains, not the game state (GOAL2C_STATE)",
    )
    ap.add_argument(
        "--state-detail",
        type=int,
        nargs="+",
        metavar="FRAME",
        help="only run both with GOAL2C_STATE_DETAIL at these frames and show what differs",
    )
    ap.add_argument(
        "--bisect",
        action="store_true",
        help="find the object whose C makes the last check's run differ (others in goalc code)",
    )
    args = ap.parse_args()
    if args.bisect:
        return bisect(args.jump, args.replay, args.seconds, not args.no_state, args.timeout)
    if args.state_detail is not None:
        env = {"GOAL2C_FINGERPRINT": "1", "GOAL2C_JUMP": args.jump, "GOAL2C_STATE": "1"}
        if args.replay:
            env["GOAL2C_REPLAY"] = str(pathlib.Path(args.replay).resolve())
        sites = state_detail(args.jump, env, args.state_detail, args.twice, args.timeout)
        for (kind, off), n in sorted(sites.items(), key=lambda kv: -kv[1]):
            print(f"  site: {kind} +{off:#x} in {n} frames")
        return 0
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
        args.jump, args.seconds, args.timeout, args.replay, args.twice, not args.no_state
    ):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
