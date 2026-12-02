"""Measure what narrowing does to the Vita's code: .text size and instruction counts.

Compiles each variant's LLVM IR (out/goal2c/vita-n<level>/jak1/*.ll, from
`vita-goal2c.py --narrow <level> --out ...`) for the Vita's Cortex-A9 with the flags the runtime
build uses (game/CMakeLists.txt), then compares:

- the total .text of all objects;
- per function (by symbol), the size and the number of Thumb-2 instructions;
- the functions named with --hot (GOAL names: "vector-dot", "(method 9 res-lump)", or a
  mangled symbol), with their instruction counts and how many of them touch the stack.

    python3 vita/scripts/narrow-measure.py --variants n0 n1 n2 [--hot names.txt] [--top 15]

The objects go to out/goal2c/narrow-measure/<variant>/ and are rebuilt only when the IR changed.
These are static numbers, not timings.
"""

import argparse
import concurrent.futures
import hashlib
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
STACK = re.compile(r"\[sp|\b(push|pop|vpush|vpop)\b")
FLAGS = [
    "--target=armv7a-none-eabihf",
    "-mthumb",
    "-mcpu=cortex-a9",
    "-mfpu=neon",
    "-mfloat-abi=hard",
    "-O2",
    "-Wno-override-module",
    "-c",
    "-x",
    "ir",
]


def tool(name: str, clang: str) -> str:
    p = pathlib.Path(clang).resolve().parent / name
    if p.exists():
        return str(p)
    found = shutil.which(name)
    if not found:
        sys.exit(f"{name} not found next to {clang} or on PATH")
    return found


def compile_one(clang: str, ll: pathlib.Path, obj: pathlib.Path) -> str | None:
    digest = hashlib.sha256(ll.read_bytes() + " ".join(FLAGS).encode()).hexdigest()
    stamp = obj.with_suffix(".sha")
    if obj.exists() and stamp.exists() and stamp.read_text() == digest:
        return None
    r = subprocess.run([clang, *FLAGS, str(ll), "-o", str(obj)], capture_output=True, text=True)
    if r.returncode != 0:
        return f"{ll.name}: {r.stderr.strip()[:500]}"
    stamp.write_text(digest)
    return None


def text_size(size_tool: str, objs: list[pathlib.Path]) -> int:
    total = 0
    for i in range(0, len(objs), 200):
        out = subprocess.run(
            [size_tool, "-A", *map(str, objs[i : i + 200])], capture_output=True, text=True
        ).stdout
        total += sum(int(m) for m in re.findall(r"^\.text\s+(\d+)", out, re.MULTILINE))
    return total


def functions(nm: str, objs: list[pathlib.Path]) -> dict[str, int]:
    """symbol (obj:name) -> size in bytes, for the function symbols. A function with a typed
    entry (name__t, the typed calling convention) counts both: name is then only the 64-bit
    entry that converts its arguments."""
    sizes = {}
    for o in objs:
        out = subprocess.run(
            [nm, "-S", "--defined-only", str(o)], capture_output=True, text=True
        ).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 4 and parts[2] in ("t", "T"):
                name = parts[3].removesuffix("__t")
                key = f"{o.stem}:{name}"
                sizes[key] = sizes.get(key, 0) + int(parts[1], 16)
    return sizes


def disasm(objdump: str, obj: pathlib.Path, sym: str) -> list[str]:
    out = subprocess.run(
        [objdump, "-d", "--no-show-raw-insn", f"--disassemble-symbols={sym}", str(obj)],
        capture_output=True,
        text=True,
    ).stdout
    return [ln for ln in out.splitlines() if re.match(r"^\s+[0-9a-f]+:\s+\S", ln)]


def mangle(goal_name: str) -> str:
    """goal2c's mangle() (CBackend.cpp)."""
    out = "g2c_"
    for c in goal_name:
        if c.isascii() and c.isalnum():
            out += c
        elif c == "-":
            out += "_"
        elif c == "?":
            out += "_P"
        elif c == "!":
            out += "_X"
        else:
            out += f"_{ord(c):02X}"
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--variants", nargs="+", default=["n0", "n1"], help="out/goal2c/vita-<v>")
    ap.add_argument("--hot", help="file with one GOAL function name or symbol per line")
    ap.add_argument("--top", type=int, default=15, help="biggest changes to list")
    ap.add_argument("--clang", default=shutil.which("clang") or "clang")
    ap.add_argument("-j", type=int, default=6)
    args = ap.parse_args()
    size_tool = tool("llvm-size", args.clang)
    nm = tool("llvm-nm", args.clang)
    objdump = tool("llvm-objdump", args.clang)

    objs: dict[str, list[pathlib.Path]] = {}
    for v in args.variants:
        src = ROOT / "out/goal2c" / f"vita-{v}" / "jak1"
        dst = ROOT / "out/goal2c/narrow-measure" / v
        dst.mkdir(parents=True, exist_ok=True)
        lls = sorted(src.glob("*.ll"))
        if not lls:
            sys.exit(f"no IR in {src}")
        jobs = [(ll, dst / (ll.stem + ".o")) for ll in lls]
        with concurrent.futures.ThreadPoolExecutor(args.j) as ex:
            errs = [e for e in ex.map(lambda j: compile_one(args.clang, *j), jobs) if e]
        for e in errs:
            print(e)
        if errs:
            return 1
        objs[v] = [dst / (ll.stem + ".o") for ll in lls]

    base = args.variants[0]
    sizes = {v: text_size(size_tool, objs[v]) for v in args.variants}
    print(f"{'variant':10} {'.text bytes':>12} {'vs ' + base:>8}")
    for v in args.variants:
        print(f"{v:10} {sizes[v]:12d} {sizes[v] / sizes[base]:8.4f}")

    fsizes = {v: functions(nm, objs[v]) for v in args.variants}
    for v in args.variants[1:]:
        common = fsizes[base].keys() & fsizes[v].keys()
        smaller = sum(1 for k in common if fsizes[v][k] < fsizes[base][k])
        bigger = sum(1 for k in common if fsizes[v][k] > fsizes[base][k])
        print(
            f"\n{v} vs {base}: {len(common)} functions, {smaller} smaller, {bigger} bigger, "
            f"{len(common) - smaller - bigger} the same"
        )
        diffs = sorted(common, key=lambda k: fsizes[v][k] - fsizes[base][k])
        print("  most smaller:")
        for k in diffs[: args.top]:
            print(f"    {k:60} {fsizes[base][k]:6d} -> {fsizes[v][k]:6d}")
        print("  most bigger:")
        for k in reversed(diffs[-args.top :]):
            if fsizes[v][k] > fsizes[base][k]:
                print(f"    {k:60} {fsizes[base][k]:6d} -> {fsizes[v][k]:6d}")

    if args.hot:
        names = [
            ln.strip()
            for ln in pathlib.Path(args.hot).read_text().splitlines()
            if ln.strip() and not ln.startswith("#")
        ]
        print("\nhot functions: Thumb-2 instructions (stack loads/stores) per variant")
        print(f"{'function':48} " + " ".join(f"{v:>14}" for v in args.variants))
        totals = {v: [0, 0] for v in args.variants}
        for name in names:
            sym = name if name.startswith("g2c_") else mangle(name)
            # the symbol may be in any object; find it in the base variant
            keys = [k for k in fsizes[base] if k.split(":", 1)[1] == sym]
            if not keys:
                print(f"{name:48} (not found: {sym})")
                continue
            obj_stem, s = keys[0].split(":", 1)
            row = []
            for v in args.variants:
                o = ROOT / "out/goal2c/narrow-measure" / v / f"{obj_stem}.o"
                ins = disasm(objdump, o, s + "__t") or disasm(objdump, o, s)
                stack = sum(1 for ln in ins if STACK.search(ln))
                totals[v][0] += len(ins)
                totals[v][1] += stack
                row.append(f"{len(ins):>7} ({stack:>4})")
            print(f"{name:48} " + " ".join(f"{r:>14}" for r in row))
        print(
            f"{'total':48} "
            + " ".join(f"{totals[v][0]:>7} ({totals[v][1]:>4})" for v in args.variants)
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
