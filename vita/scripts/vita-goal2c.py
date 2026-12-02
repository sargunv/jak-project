"""Translate all of a game's GOAL code to LLVM IR (or C) with goal2c, for the Vita runtime.

The Vita runs no code from GOAL memory: every function of every object is compiled ahead of time
into the executable, and when the runtime links an object it puts each function's native
pointer where its code would be (see game/vita/vita_kernel.cpp). This makes that code, from
goal2c's LLVM IR (the Vita's backend, built with clang) or, with --backend c, from its C (built
with VitaSDK's gcc). The folder holds one or the other, and the Vita build uses what it finds:

1. (mi): the game's objects in out/<game>/obj, built on this machine.
2. res-h and level-h (and Jak 2's bounding-box and geometry) are translated during a (mi), with
   GOAL2C_EMIT_DIR and GOAL2C_EMIT_ONLY: translated after the build, their objects differ from
   the game's (inspect methods that depend on which types exist at that point of the build).
3. Every other v3 object (code) is translated with (asm-file <src> :goal2ll <out>/<obj>.ll),
   with GOAL2C_LL_VITA=1 (only the native IR, each call checking its native pointer), or
   (asm-file <src> :goal2c <out>/<obj>.c).
4. goalc's object for each translation (<obj>.ll.o, <obj>.c.o) must be the game's
   out/<game>/obj/<obj>.o byte for byte, since the code finds statics and functions at their
   offsets in the loaded object. An object that differs is left out (its functions then trap
   when called).
5. registry.c lists every file's table (g2c_vita_files) for the runtime.

The Vita data bundle (vita/scripts/vita-data.py) must carry these same objects.

    python3 vita/scripts/vita-goal2c.py [--game jak1|jak2|jak3] [--backend llvm|c]
        [--out out/goal2c/vita/<game>] [--narrow 0|1|2]

--narrow (LLVM IR only) keeps GOAL registers in 32 bits: 1 where that's exact, 2 also registers
of structure types (basics, symbols...), 3 (pointer x) ones too, which broke the game
(goalc/c_backend/LLVMNarrow.h). It sets GOAL2C_NARROW for goalc. GOAL2C_TYPED_CALLS=1 in the
environment adds the typed calling convention.

Only files whose text changed are replaced, so the Vita build recompiles only those.
"""

import argparse
import collections
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
GOALC = ROOT / "build" / "Release" / "bin" / "goalc" / "goalc"
INFO_RE = {
    "c": re.compile(r"^const g2c_file_info (\w+) = ", re.MULTILINE),
    "llvm": re.compile(r"^@(\w+) = constant %g2c_file_info ", re.MULTILINE),
}
# translated during the game's build (see the module's doc), by game
EMIT_IN_BUILD_BY_GAME = {
    "jak1": {
        "res-h": "goal_src/jak1/engine/entity/res-h.gc",
        "level-h": "goal_src/jak1/engine/level/level-h.gc",
    },
    "jak2": {
        "res-h": "goal_src/jak2/engine/entity/res-h.gc",
        "level-h": "goal_src/jak2/engine/level/level-h.gc",
        "bounding-box": "goal_src/jak2/engine/geometry/bounding-box.gc",
        "geometry": "goal_src/jak2/engine/geometry/geometry.gc",
    },
    # Jak 3 (as vita/scripts/goal2c-mixed.py's EMIT_IN_BUILD_BY_GAME)
    "jak3": {
        "res-h": "goal_src/jak3/engine/entity/res-h.gc",
        "level-h": "goal_src/jak3/engine/level/level-h.gc",
        "bounding-box": "goal_src/jak3/engine/geometry/bounding-box.gc",
        "geometry": "goal_src/jak3/engine/geometry/geometry.gc",
        "matrix-h": "goal_src/jak3/engine/math/matrix-h.gc",
        "matrix": "goal_src/jak3/engine/math/matrix.gc",
        "matrix-compose": "goal_src/jak3/engine/math/matrix-compose.gc",
        "quaternion": "goal_src/jak3/engine/math/quaternion.gc",
        "art-h": "goal_src/jak3/engine/data/art-h.gc",
        "collide-cache-h": "goal_src/jak3/engine/collide/collide-cache-h.gc",
        "sparticle-launcher-h": "goal_src/jak3/engine/gfx/sprite/particles/sparticle-launcher-h.gc",
        "nav-mesh-h": "goal_src/jak3/engine/nav/nav-mesh-h.gc",
        "spatial-hash-h": "goal_src/jak3/engine/spatial-hash/spatial-hash-h.gc",
    },
}
# Jak 2 and 3 build these from Jak 1's PC port sources (goal_src/jak2/lib/project-lib.gp)
SHARED_SOURCES = {
    game: [
        "goal_src/jak1/pc/pckernel-h.gc",
        "goal_src/jak1/pc/pckernel-common.gc",
        "goal_src/jak1/pc/debug/pc-debug-common.gc",
    ]
    for game in ("jak2", "jak3")
}
GAME = "jak1"
EMIT_IN_BUILD = EMIT_IN_BUILD_BY_GAME[GAME]


def objects() -> list[tuple[str, str]]:
    """(object, source) for each code object the game's build made (out/<game>/obj/*.o), in build
    order (goal_src/<game>/build/all_objs.json, then the PC port's files, which it doesn't list)."""
    sources = collections.defaultdict(list)
    for path in (ROOT / "goal_src" / GAME).rglob("*.gc"):
        sources[path.stem].append(path.relative_to(ROOT).as_posix())
    for src in SHARED_SOURCES.get(GAME, []):
        sources[pathlib.Path(src).stem] = [src]
    built = {p.stem for p in (ROOT / f"out/{GAME}/obj").glob("*.o")}
    found, seen = [], set()
    table = json.loads((ROOT / f"goal_src/{GAME}/build/all_objs.json").read_text())
    for obj, src_name, version, _dgos, _folder in table:
        # code: version 3 in Jak 1 and 2, 5 in Jak 3
        if version in (3, 5) and obj in built and len(sources.get(src_name, [])) == 1:
            found.append((obj, sources[src_name][0]))
            seen.add(obj)
    for obj in sorted(built - seen):
        if len(sources.get(obj, [])) == 1:
            found.append((obj, sources[obj][0]))
            seen.add(obj)
    for obj in sorted(built - seen):
        print(f"{obj}: no single source file for it, left out")
    return found


def goalc(form: str, log: pathlib.Path, env: dict[str, str] | None = None) -> bool:
    cmd = [
        str(GOALC),
        "-g",
        GAME,
        "--proj-path",
        str(ROOT),
        "--disable-ansi",
        "-c",
        form,
    ]
    with open(log, "w") as f:
        r = subprocess.run(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, env=env)
    if r.returncode != 0:
        print(f"goalc failed (exit {r.returncode}), see {log}")
    return r.returncode == 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--game", choices=["jak1", "jak2", "jak3"], default="jak1")
    ap.add_argument("--out", default="", help="folder for the code (out/goal2c/vita/<game>)")
    ap.add_argument(
        "--backend",
        choices=["llvm", "c"],
        default="llvm",
        help="goal2c's LLVM IR (default, the Vita's backend) or its C",
    )
    ap.add_argument(
        "--narrow",
        type=int,
        choices=[0, 1, 2, 3],
        default=int(os.environ.get("GOAL2C_NARROW", "0") or 0),
        help="32-bit GOAL registers: 0 off, 1 where exact, 2 also structure types, 3 pointers too "
        "(default: $GOAL2C_NARROW or 0)",
    )
    args = ap.parse_args()
    global GAME, EMIT_IN_BUILD
    GAME = args.game
    EMIT_IN_BUILD = EMIT_IN_BUILD_BY_GAME[GAME]
    args.out = args.out or f"out/goal2c/vita/{GAME}"
    ext = "ll" if args.backend == "llvm" else "c"
    tag = "goal2ll" if args.backend == "llvm" else "goal2c"
    base_env = dict(os.environ)
    if args.backend == "llvm":
        base_env["GOAL2C_LL_VITA"] = "1"
        base_env["GOAL2C_NARROW"] = str(args.narrow)
    final = (ROOT / args.out).resolve()
    # translated into a staging folder, then only the files that changed are replaced, so the
    # Vita build recompiles only those
    out = final.with_name(final.name + ".new")
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    logs = out / "logs"
    logs.mkdir(exist_ok=True)

    if not goalc("(mi)", logs / "mi.log"):
        return 1
    for src in EMIT_IN_BUILD.values():
        (ROOT / src).touch()  # so the next (mi) builds them again
    env = dict(base_env, GOAL2C_EMIT_DIR=str(out), GOAL2C_EMIT_ONLY=",".join(EMIT_IN_BUILD))
    if args.backend == "llvm":
        env["GOAL2C_EMIT_LLVM"] = "1"
    if not goalc("(mi)", logs / "emit-in-build.log", env):
        return 1
    if args.backend == "llvm":
        for obj in EMIT_IN_BUILD:  # the C is always written there too
            for f in (out / f"{obj}.c", out / f"{obj}.c.o"):
                f.unlink(missing_ok=True)

    objs = [(o, s) for o, s in objects() if o not in EMIT_IN_BUILD]
    forms = " ".join(
        f'(asm-file "{s}" :{tag} "{(out / o).as_posix()}.{ext}")' for o, s in objs
    )
    if not goalc(f"(begin (mi) {forms})", logs / "translate.log", base_env):
        return 1

    text = "".join(
        (logs / n).read_text(errors="replace")
        for n in ("emit-in-build.log", "translate.log")
    )
    names = [o for o, _ in objs] + list(EMIT_IN_BUILD)
    same, infos = 0, []
    for obj in names:
        code, ours = out / f"{obj}.{ext}", out / f"{obj}.{ext}.o"
        game = ROOT / f"out/{GAME}/obj" / f"{obj}.o"
        if not code.exists():
            print(f"{obj}: no {ext} written")
            continue
        if not ours.exists() or ours.read_bytes() != game.read_bytes():
            code.rename(code.with_suffix(f".{ext}.mismatch"))
            print(f"{obj}: goalc's object differs from the game's, left out")
            continue
        m = INFO_RE[args.backend].search(code.read_text(encoding="utf-8"))
        if m:
            infos.append(m.group(1))
            same += 1
    done = re.findall(rf"\[{tag}\] (\S+): (\d+) functions translated, (\d+) not", text)
    total = sum(int(t) for _, t, _ in done)
    skipped = sum(int(s) for _, _, s in done)
    tops = len(re.findall(rf"\[{tag}\]   top level not translated", text))
    narrowed = re.findall(
        r"narrowed (\d+) of (\d+) GPR registers \((\d+) by value, (\d+) by use, (\d+) by type\)",
        text,
    )
    if narrowed:
        n = [sum(int(x[i]) for x in narrowed) for i in range(5)]
        print(
            f"narrowed {n[0]} of {n[1]} GPR registers: {n[2]} by value, {n[3]} by use, "
            f"{n[4]} by type"
        )
    what = "LLVM IR" if args.backend == "llvm" else "C"
    print(
        f"{same} of {len(names)} objects, {total} functions in {what}, {skipped} not, "
        f"{len(names) - tops} top levels in {what}"
    )
    for line in re.findall(rf"\[{tag}\]   (?:top level )?not translated: (.*)", text):
        print(f"  not translated: {line}")

    reg = "/* Generated by vita/scripts/vita-goal2c.py. Do not edit. */\n"
    reg += '#include "goal2c_rt.h"\n\n'
    reg += "".join(f"extern const g2c_file_info {i};\n" for i in infos)
    reg += "\nconst g2c_file_info* const g2c_vita_files[] = {\n"
    reg += "".join(f"  &{i},\n" for i in infos)
    reg += "  0\n};\n"
    (out / "registry.c").write_text(reg, encoding="utf-8")

    final.mkdir(parents=True, exist_ok=True)
    changed = 0
    for f in out.iterdir():
        if f.is_file():
            t = final / f.name
            if not t.exists() or t.read_bytes() != f.read_bytes():
                shutil.copy2(f, t)
                changed += 1
    for t in final.iterdir():
        if t.is_file() and not (out / t.name).exists():
            t.unlink()
    shutil.rmtree(final / "logs", ignore_errors=True)
    shutil.move(str(logs), str(final / "logs"))
    shutil.rmtree(out)
    print(
        f"{final.relative_to(ROOT)}: {changed} files changed; registry.c lists the tables"
    )
    return 0 if same == len(names) else 1


if __name__ == "__main__":
    sys.exit(main())
