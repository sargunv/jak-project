"""The bench VPK's inputs (vita/bench): goal2c's C against its LLVM IR, and narrowing.

Variants: c64 (the C, gcc), ll64 (the IR, clang), lln (the IR narrowed where exact,
GOAL2C_NARROW=1) and llt (narrowed, with the typed calling convention: GOAL2C_TYPED_CALLS=1, as
the Vita runtime builds by default). See goalc/c_backend/LLVMNarrow.h. The Vita's lln and llt
are translated for 32-bit pointers (GOAL2C_PTR32=1), this machine's without (*-host).

Steps, all by default (run them one at a time with --steps):

- translate: compile the game ((mi)), then translate math.gc, vector.gc and res.gc with
  (asm-file <src> :goal2c <obj>.c :goal2ll <obj>.ll) into out/goal2c/vita-bench/, and again with
  the narrowing switches into lln/, lln-host/, llt/ and llt-host/ there (the -host ones without
  32-bit pointers, for this 64-bit machine, where goal2c's stack addresses need 64 bits). goalc's
  object for each
  (<obj>.ll.o) must match the game's out/jak1/obj/<obj>.o byte for byte.
- gen: the bench's generated inputs there: bench_data.h (the objects' segments, so statics hold
  their constants, and math.gc's cases with goalc's results from goalc-test when they exist) and
  each variant's IR with its symbols renamed (<obj>.ll64.ll, <obj>.lln.ll, <obj>.llt.ll and their
  -host twins; the C is renamed with -D). See vita/bench/bench.c.
- host: build the bench for this machine (C and IR with cc) and run it: every check must pass.
- sizes: compile each file for ARMv7 with VitaSDK's gcc and with clang, in Thumb-2 and ARM, and
  count the bytes of code (the sizes of the function symbols, from nm). Writes bench_sizes.h
  (Thumb-2, as the VPK) and sizes.txt.
- mutate (not by default; after gen): swap operations in each function's 64-bit IR, one per
  build, and check that the bench's checks fail. Writes mutate.txt with the mutants they miss.

    python3 vita/scripts/llvm-spike.py [--steps translate gen host sizes mutate] [--clang clang]

mise run vita:bench runs this, then builds the VPK and runs it in Vita3K.
"""

import argparse
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out" / "goal2c" / "vita-bench"
BIN = ROOT / "build" / "Release" / "bin"
RUNTIME = ROOT / "goalc" / "c_backend" / "runtime"
BENCH = ROOT / "vita" / "bench"
FILES = [
    ("math", "goal_src/jak1/engine/math/math.gc"),
    ("vector", "goal_src/jak1/engine/math/vector.gc"),
    ("res", "goal_src/jak1/engine/entity/res.gc"),
]
# the names each variant renames: what the generated code imports and exports
RUNTIME_NAMES = ["g2c_mem", "g2c_pp_ptr", "g2c_rt_symbol", "g2c_rt_static"]
VARIANTS = ["c64", "ll64", "lln", "llt"]
# the narrowed variants' translations: folder under OUT, goalc's switches
NARROWED = {
    "lln": {"GOAL2C_NARROW": "1", "GOAL2C_PTR32": "1"},
    "lln-host": {"GOAL2C_NARROW": "1"},
    "llt": {"GOAL2C_NARROW": "1", "GOAL2C_TYPED_CALLS": "1", "GOAL2C_PTR32": "1"},
    "llt-host": {"GOAL2C_NARROW": "1", "GOAL2C_TYPED_CALLS": "1"},
}
ARM = ["-mcpu=cortex-a9", "-mfpu=neon", "-mfloat-abi=hard"]


def renames(sfx: str) -> list[str]:
    names = list(RUNTIME_NAMES)
    for obj, _ in FILES:
        names += [f"g2c_{obj}_info", f"g2c_{obj}_funcs", f"g2c_{obj}_link"]
    return names


def c_flags(sfx: str) -> list[str]:
    """The C of variant sfx: its names renamed, arm64's edge cases (the IR follows the backend
    that compiled it: goalc's arm64 one here)."""
    flags = ["-std=c11", "-O2", f"-I{RUNTIME}", "-DG2C_SEM_ARM64"]
    flags += [f"-D{n}={n}_{sfx}" for n in renames(sfx)]
    return flags


def run(cmd: list[str], **kw) -> subprocess.CompletedProcess:
    r = subprocess.run(cmd, check=False, **kw)
    if r.returncode != 0:
        print("failed: " + " ".join(cmd))
        sys.exit(1)
    return r


def translate_into(out: pathlib.Path, switches: dict[str, str], with_c: bool) -> None:
    out.mkdir(parents=True, exist_ok=True)
    forms = ["(mi)"]
    for obj, src in FILES:
        o = out.relative_to(ROOT) / obj
        c = f' :goal2c "{o}.c"' if with_c else ""
        forms.append(f'(asm-file "{src}"{c} :goal2ll "{o}.ll")')
    cmd = [str(BIN / "goalc/goalc"), "-g", "jak1", "--proj-path", str(ROOT), "--disable-ansi"]
    cmd += ["-c", "(begin " + " ".join(forms) + ")"]
    log = out / "translate.log"
    env = {k: v for k, v in os.environ.items() if not k.startswith("GOAL2C_")}
    env.update(switches)
    with open(log, "w") as f:
        r = subprocess.run(cmd, check=False, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, env=env)
    if r.returncode != 0:
        print(f"translate: goalc failed, see {log}")
        sys.exit(1)
    text = log.read_text(errors="replace")
    for obj, _ in FILES:
        ours, game = out / f"{obj}.ll.o", ROOT / "out/jak1/obj" / f"{obj}.o"
        if not game.exists() or ours.read_bytes() != game.read_bytes():
            print(f"translate: {obj}: goalc's object differs from the game's ({game})")
            sys.exit(1)
    pat = r"\[goal2(?:c|ll)\] (\S+): (\d+) functions translated, (\d+) not translated -> (\S+)"
    for obj, n, skipped, path in re.findall(pat, text):
        where = (ROOT / path).relative_to(OUT)
        print(f"translate: {obj}: {n} functions, {skipped} not -> {where}")
    for line in re.findall(r"\[goal2ll\]   (narrowed .*|typed convention: .*)", text):
        print(f"translate:   {line}")
    if "not translated:" in text:
        print(f"translate: some functions weren't translated, see {log}")
        sys.exit(1)


def translate() -> None:
    translate_into(OUT, {}, True)
    for name, switches in NARROWED.items():
        translate_into(OUT / name, switches, False)


def segments(obj_file: pathlib.Path) -> list[bytes]:
    """The three segments' data of a GOAL v3 object (ObjectGenerator::generate_header_v3)."""
    d = obj_file.read_bytes()
    if d[:4] != b"GOAL" or struct.unpack_from("<I", d, 8)[0] != 3:
        raise SystemExit(f"{obj_file}: not a v3 GOAL object")
    code = struct.unpack_from("<6I", d, 40)
    start = struct.unpack_from("<I", d, 64)[0]
    return [d[start + code[2 * s] : start + code[2 * s] + code[2 * s + 1]] for s in range(3)]


def c_bytes(b: bytes) -> str:
    rows = [", ".join(str(x) for x in b[i : i + 24]) for i in range(0, len(b), 24)]
    return "{" + (",\n  ".join(rows) if rows else "0") + "}"


def gen() -> None:
    out = ["/* Generated by vita/scripts/llvm-spike.py. Do not edit. */", "#include <stdint.h>", ""]
    objs = []
    for obj, _ in FILES:
        segs = segments(OUT / f"{obj}.ll.o")
        for s, data in enumerate(segs):
            out.append(f"static const unsigned char bench_seg_{obj}_{s}[] = {c_bytes(data)};")
        objs.append((obj, [len(x) for x in segs]))
    out.append(
        "typedef struct {\n  const char* name;\n  const unsigned char* seg[3];\n"
        "  unsigned size[3];\n} bench_obj;"
    )
    out.append("static const bench_obj bench_objs[] = {")
    for obj, sizes in objs:
        segs = ", ".join(f"bench_seg_{obj}_{s}" for s in range(3))
        out.append(f'  {{"{obj}", {{{segs}}}, {{{", ".join(map(str, sizes))}}}}},')
    out.append("};\n#define BENCH_NOBJS " + str(len(objs)) + "\n")

    # math.gc's cases, and goalc's results if goalc-test wrote them
    ref = {}
    ref_file = ROOT / "out/goal2c/jak1-test/math_reference.txt"
    if ref_file.exists():
        for line in ref_file.read_text().splitlines():
            if not line.strip():
                continue
            idx, v = line.split()
            if v != "-":
                ref[int(idx)] = int(v)
    cases = []
    for line in (ROOT / "test/goal2c/math_cases.txt").read_text().splitlines():
        if line.startswith("#") or not line.strip():
            continue
        fn, kind, *args = line.split()
        vals = []
        for a in args:
            if a.startswith("i:"):
                vals.append(int(a[2:]) & 0xFFFFFFFFFFFFFFFF)
            else:
                # sign-extended, as goalc moves a float to a GPR (the typed calling convention
                # relies on it; goalc-test passes (the-as float #x...), zero-extended)
                bits = struct.unpack("<i", struct.pack("<f", float(a[2:])))[0]
                vals.append(bits & 0xFFFFFFFFFFFFFFFF)
        cases.append((fn, kind, vals))
    out.append(
        "typedef struct {\n  const char* fn;\n  const char* kind;\n  int nargs;\n"
        "  uint64_t args[8];\n  int has_ref;\n  int64_t ref;\n} bench_math_case;"
    )
    out.append("static const bench_math_case bench_math_cases[] = {")
    for i, (fn, kind, vals) in enumerate(cases):
        a = ", ".join(f"{v}ull" for v in vals) or "0"
        r = ref.get(i)
        has = 1 if r is not None else 0
        out.append(f'  {{"{fn}", "{kind}", {len(vals)}, {{{a}}}, {has}, {r or 0}ll}},')
    out.append("};\n#define BENCH_NMATH " + str(len(cases)))
    (OUT / "bench_data.h").write_text("\n".join(out) + "\n")
    print(f"gen: bench_data.h ({len(cases)} math cases, {len(ref)} with goalc's result)")

    for obj, _ in FILES:
        for sfx, src, name in (
            ("ll64", f"{obj}.ll", "ll64"),
            ("lln", f"lln/{obj}.ll", "lln"),
            ("lln", f"lln-host/{obj}.ll", "lln-host"),
            ("llt", f"llt/{obj}.ll", "llt"),
            ("llt", f"llt-host/{obj}.ll", "llt-host"),
        ):
            text = (OUT / src).read_text()
            for n in renames(sfx):
                text = re.sub(rf"@{n}\b", f"@{n}_{sfx}", text)
            (OUT / f"{obj}.{name}.ll").write_text(text)
    print("gen: renamed IR for the variants")


def host_cc() -> list[str]:
    cc = [os.environ.get("CC", "/usr/bin/cc")]
    cache = BIN / "CMakeCache.txt"
    if sys.platform == "darwin" and cache.exists():
        m = re.search(r"^CMAKE_OSX_SYSROOT:PATH=(.+)$", cache.read_text(errors="replace"), re.M)
        if m and m.group(1).strip():
            cc += ["-isysroot", m.group(1).strip()]
    return cc


def host_compile(cc: list[str], obj: str, sfx: str, src: pathlib.Path | None = None) -> str:
    """One variant's object of one file, for this machine; src replaces its IR (mutate)."""
    d = OUT / "host"
    o = d / f"{obj}.{sfx}.o"
    if sfx.startswith("c"):
        run([*cc, *c_flags(sfx), "-c", str(OUT / f"{obj}.c"), "-o", str(o)])
    else:
        # this 64-bit machine gets lln and llt without 32-bit pointers (*-host)
        ll = src or OUT / f"{obj}.{sfx + '-host' if sfx in ('lln', 'llt') else sfx}.ll"
        run([*cc, "-O2", "-Wno-override-module", "-c", "-x", "ir", str(ll), "-o", str(o)])
    return str(o)


def host_link(cc: list[str], objs: list[str]) -> pathlib.Path:
    """The bench's own code, compiled once per run, linked with the variants' objects."""
    d = OUT / "host"
    exe = d / "bench"
    own = []
    for f in ("bench.c", "variants.c", "host_main.c"):
        o = d / f"{f}.o"
        if f not in host_link.compiled:
            flags = ["-std=c11", "-O2", "-Wall", "-Wextra", f"-I{RUNTIME}", f"-I{OUT}"]
            run([*cc, *flags, "-c", str(BENCH / f), "-o", str(o)])
            host_link.compiled.add(f)
        own.append(str(o))
    run([*cc, *own, *objs, "-o", str(exe)])
    return exe


host_link.compiled = set()


def host() -> None:
    (OUT / "host").mkdir(exist_ok=True)
    cc = host_cc()
    objs = [host_compile(cc, obj, sfx) for obj, _ in FILES for sfx in VARIANTS]
    d = OUT / "host"
    exe = host_link(cc, objs)
    r = subprocess.run([str(exe), "--quick"], check=False, capture_output=True, text=True)
    (d / "bench.log").write_text(r.stdout + r.stderr)
    for line in r.stdout.splitlines():
        if line.startswith(("check:", "RESULT", "ERROR", "  ", "digests")):
            print("host: " + line)
    if r.returncode != 0:
        print(f"host: FAIL, see {d / 'bench.log'}")
        sys.exit(1)


# mutate: an operation and what it becomes
# fmt: off
MUTATIONS = {
    "fmul": "fadd", "fadd": "fsub", "fsub": "fadd", "fdiv": "fmul",
    "add": "sub", "sub": "add", "mul": "add", "and": "or", "or": "xor", "xor": "and",
    "shl": "lshr", "lshr": "shl", "ashr": "lshr",
    "icmp eq": "icmp ne", "icmp ne": "icmp eq", "icmp slt": "icmp sge", "icmp sge": "icmp slt",
    "icmp sgt": "icmp sle", "icmp sle": "icmp sgt", "icmp ult": "icmp uge",
    "icmp uge": "icmp ult", "icmp ugt": "icmp ule", "icmp ule": "icmp ugt",
    "fcmp olt": "fcmp oge", "fcmp oge": "fcmp olt", "fcmp ogt": "fcmp ole",
    "fcmp ole": "fcmp ogt", "fcmp oeq": "fcmp one", "fcmp one": "fcmp oeq",
}
# fmt: on
# the rest of an operation that leaves its operand as it is: `add i64 %x, 0`, `and i32 %x, -1`
IDENTITY_RE = re.compile(r"[^,\n]*, (0|-1)(?=[ \t]*(;|$))", re.MULTILINE)
MUT_RE = re.compile(
    r"(= )(" + "|".join(sorted((re.escape(k) for k in MUTATIONS), key=len, reverse=True)) + r") "
)


def mutate(sites: int) -> None:
    """Checks that the bench's checks catch a wrong result in each GOAL function the cases call:
    for each function of the 64-bit IR (prelude helpers and wrappers left out), up to `sites`
    operations spread over its body are each swapped for another (fmul for fadd, slt for sge...),
    one per build, and the bench (checks only) must fail. Lists the mutants it didn't catch, the
    ones in functions a case calls first: those are the checks' blind spots (or operations whose
    change changes nothing); the others are in functions no case calls directly."""
    (OUT / "host").mkdir(exist_ok=True)
    cc = host_cc()
    base = {(obj, sfx): host_compile(cc, obj, sfx) for obj, _ in FILES for sfx in VARIANTS}
    objs = list(base.values())
    exe = host_link(cc, objs)
    r = subprocess.run([str(exe), "--checks"], check=False, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit("mutate: the bench fails without a mutant: run gen and host first")
    line = re.search(r"^called: (.*)$", r.stdout, re.MULTILINE)
    called = set(filter(None, line.group(1).split(";"))) if line else set()
    caught = hung = 0
    escaped: list[str] = []
    for obj, _ in FILES:
        path = OUT / f"{obj}.ll64.ll"
        text = path.read_text()
        # each function's GOAL name, from the file's table
        strs = dict(re.findall(r'^(@\.str\.\d+) = .*? c"(.*)\\00"$', text, re.MULTILINE))
        entry = r"%g2c_func_entry \{ ptr (@\.str\.\d+), ptr @(\S+),"
        goal = {fn: strs.get(s, "?") for s, fn in re.findall(entry, text)}
        define = r"^define [^@]*@(\S+?)\(.*?^}$"
        funcs = list(re.finditer(define, text, re.MULTILINE | re.DOTALL))
        for f in funcs:
            name = f.group(1)
            head = text[f.start() : text.index("\n", f.start())]
            if "alwaysinline" in head or name.endswith(("__q", "__arr")) or "_link_" in name:
                continue
            body = f.group(0)
            # operations whose change would change nothing (x + 0, x & -1...) left out
            ops = [o for o in MUT_RE.finditer(body) if not IDENTITY_RE.match(body, o.end())]
            if not ops:
                continue
            picks = sorted(
                {ops[(len(ops) * k) // sites].start() for k in range(min(sites, len(ops)))}
            )
            for at in picks:
                m = MUT_RE.match(body, at)
                new_body = body[:at] + m.group(1) + MUTATIONS[m.group(2)] + " " + body[m.end() :]
                fd, tmp = tempfile.mkstemp(suffix=".ll", dir=OUT / "host")
                os.close(fd)
                try:
                    pathlib.Path(tmp).write_text(text[: f.start()] + new_body + text[f.end() :])
                    host_compile(cc, obj, "ll64", pathlib.Path(tmp))
                    exe = host_link(cc, objs)
                    try:
                        r = subprocess.run(
                            [str(exe), "--checks"], check=False, capture_output=True, timeout=20
                        )
                        failed = r.returncode != 0
                    except subprocess.TimeoutExpired:
                        failed = True  # a loop that no longer ends: never reaches RESULT: OK
                        hung += 1
                finally:
                    os.unlink(tmp)
                line = body[: m.end()].count("\n")
                g = goal.get(name, "?")
                how = (
                    "a case calls it" if g in called else "only through other functions, if at all"
                )
                label = f"{g} (+{line}: {m.group(2)} -> {MUTATIONS[m.group(2)]}): {how}"
                if failed:
                    caught += 1
                else:
                    escaped.append(label)
            print(f"mutate: {obj} {name}: {len(picks)} mutants", flush=True)
        host_compile(cc, obj, "ll64")  # the unmutated object back before the next file's
    host_link(cc, objs)
    total = caught + len(escaped)
    report = [f"mutate: {caught} of {total} mutants caught ({hung} by hanging), {len(escaped)} not"]
    report += [f"  not caught: {e}" for e in sorted(escaped, key=lambda e: "a case" not in e)]
    (OUT / "mutate.txt").write_text("\n".join(report) + "\n")
    print("\n".join(report))


def vitasdk_bin(tool: str) -> str:
    sdk = os.environ.get("VITASDK")
    if not sdk:
        raise SystemExit("set VITASDK (mise sets it)")
    return str(pathlib.Path(sdk) / "bin" / f"arm-vita-eabi-{tool}")


def code_bytes(obj: pathlib.Path) -> int:
    """Bytes of code: the sizes of the defined function symbols (t/T), alignment padding left
    out, the wrappers and link functions in."""
    r = run([vitasdk_bin("nm"), "-S", "--defined-only", str(obj)], capture_output=True, text=True)
    total = 0
    for line in r.stdout.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in ("t", "T"):
            total += int(parts[1], 16)
    return total


def sizes(clang: str) -> None:
    d = OUT / "arm"
    d.mkdir(exist_ok=True)
    gcc = vitasdk_bin("gcc")
    version = run([clang, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    gcc_version = run([gcc, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    table = {}
    for mode in ("thumb", "arm"):
        for obj, _ in FILES:
            for sfx in VARIANTS:
                o = d / f"{obj}.{sfx}.{mode}.o"
                if sfx.startswith("c"):
                    flag = "-mthumb" if mode == "thumb" else "-marm"
                    run([gcc, *c_flags(sfx), flag, "-c", str(OUT / f"{obj}.c"), "-o", str(o)])
                else:
                    # --target=thumbv7a alone still gives ARM code for IR input: -mthumb does it
                    t = ["-mthumb"] if mode == "thumb" else ["-marm"]
                    run(
                        [
                            clang,
                            "--target=armv7a-none-eabihf",
                            *ARM,
                            *t,
                            "-O2",
                            "-Wno-override-module",
                            "-c",
                            "-x",
                            "ir",
                            str(OUT / f"{obj}.{sfx}.ll"),
                            "-o",
                            str(o),
                        ]
                    )
                table[(mode, obj, sfx)] = code_bytes(o)
    lines = [f"gcc: {gcc_version}", f"clang: {version}", "bytes of code (nm -S, t/T symbols)"]
    for mode in ("thumb", "arm"):
        lines.append(f"{mode}: file C LLVM LLVM/C | narrowed /LLVM | typed /LLVM")
        tot = [0, 0, 0, 0]
        for obj, _ in FILES:
            s = [table[(mode, obj, v)] for v in VARIANTS]
            tot = [a + b for a, b in zip(tot, s, strict=True)]
            lines.append(
                f"  {obj} {s[0]} {s[1]} {s[1] / s[0]:.2f} | {s[2]} {s[2] / s[1]:.2f} | "
                f"{s[3]} {s[3] / s[1]:.2f}"
            )
        t = tot
        lines.append(
            f"  total {t[0]} {t[1]} {t[1] / t[0]:.2f} | {t[2]} {t[2] / t[1]:.2f} | "
            f"{t[3]} {t[3] / t[1]:.2f}"
        )
    (OUT / "sizes.txt").write_text("\n".join(lines) + "\n")
    for line in lines:
        print("sizes: " + line)
    h = ["/* Generated by vita/scripts/llvm-spike.py. Do not edit. */"]
    h.append(
        f'#define BENCH_SIZES_METHOD "Thumb-2, -O2, sizes of function symbols; {gcc_version}; '
        f'{version}"'
    )
    h.append("typedef struct {\n  const char* file;\n  unsigned bytes[4];\n} bench_size;")
    h.append("static const bench_size bench_sizes[] = {")
    for obj, _ in FILES:
        b = ", ".join(str(table[("thumb", obj, v)]) for v in VARIANTS)
        h.append(f'  {{"{obj}", {{{b}}}}},')
    h.append("};\n#define BENCH_NSIZES " + str(len(FILES)))
    (OUT / "bench_sizes.h").write_text("\n".join(h) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--steps", nargs="+", default=["translate", "gen", "host", "sizes"])
    ap.add_argument("--clang", default=shutil.which("clang") or "clang", help="clang for ARMv7")
    ap.add_argument("--sites", type=int, default=3, help="mutate: operations per function")
    args = ap.parse_args()
    if "translate" in args.steps:
        translate()
    if "gen" in args.steps:
        gen()
    if "host" in args.steps:
        host()
    if "sizes" in args.steps:
        sizes(args.clang)
    if "mutate" in args.steps:
        mutate(args.sites)
    return 0


if __name__ == "__main__":
    sys.exit(main())
