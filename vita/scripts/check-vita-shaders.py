"""Check the renderer's shaders for the PS Vita without a Vita.

On the Vita, Shader.cpp rewrites each shader for vitaGL (vita_glsl.cpp and prelude_vita.glsl),
vitaGL translates the GLSL to Cg, and libshacccg compiles the Cg on the device. libshacccg only
runs on a Vita (or in Vita3K with one copied from a Vita), so this does the first two steps on the
desktop with vita/tools/glsl-translate, built from vitaGL's own translator, and then compiles the
Cg with NVIDIA's Cg compiler (cgc 3.1, profiles gp4vp and gp4fp) as a stand-in for libshacccg.
cgc's Cg is close to Sony's but not the same: passing it is evidence, not proof.

    python3 vita/scripts/check-vita-shaders.py                     # translate only
    python3 vita/scripts/check-vita-shaders.py --cgc ssh:optiplex  # and compile with cgc there

cgc is an x86-64 binary (Linux, Windows, or macOS through Rosetta). --cgc takes its path, or
ssh:<host> for a Linux machine with it in ~/.cache/jak-vita-port/cg/usr/bin/cgc (from
https://developer.download.nvidia.com/cg/Cg_3.1/Cg-3.1_April2012_x86_64.tgz). The output, the GLSL
and Cg of each shader, is in out/vita-shaders/.
"""

import argparse
import hashlib
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
SHADER_DIR = ROOT / "game/graphics/opengl_renderer/shaders"
TOOL_DIR = ROOT / "vita/tools/glsl-translate"
BUILD_DIR = ROOT / "out/build/vita-host/glsl-translate"
OUT_DIR = ROOT / "out/vita-shaders"

# What Jak 1 draws (docs/android/SHADERS.md), Geyser Rock's first
JAK1_SHADERS = [
    "tfrag3",
    "shrub",
    "tie_wind",
    "etie",
    "etie_base",
    "merc2",
    "emerc",
    "generic",
    "eye",
    "shadow",
    "sprite3_3d",
    "sprite_distort_instanced",
    "direct_basic",
    "direct_basic_textured",
    "post_processing",
    "ocean_common",
    "ocean_texture",
    "ocean_texture_mipmap",
    "sky_blend",
    "depth_cue",
    "solid_color",
    "simple_texture",
]

# what vita/CMakeLists.txt builds vitaGL with, for its translator
VITAGL_FLAGS = ["-DHAVE_GLSL_UBOS", "-DHAVE_GLSL_TEXTURE_SIZE"]

sys.path.insert(0, str(ROOT / "android/scripts"))
check_shaders = __import__("check-shaders")


def pins() -> dict:
    text = (ROOT / "vita/tools/versions.sh").read_text()
    values = dict(re.findall(r"^(VITAGL_\w+)=(\S+)$", text, re.M))
    values["VITAGL_SRC_URL"] = values["VITAGL_SRC_URL"].replace(
        "$VITAGL_COMMIT", values["VITAGL_COMMIT"]
    )
    return values


def vitagl_source() -> pathlib.Path:
    """vitaGL's source at the pinned commit, downloaded and unpacked once."""
    p = pins()
    cache = pathlib.Path(
        os.environ.get("OG_VITA_CACHE", pathlib.Path.home() / ".cache/opengoal-vita")
    )
    archive = cache / "downloads" / f"vitaGL-{p['VITAGL_COMMIT']}.tar.gz"
    if not archive.exists():
        archive.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(p["VITAGL_SRC_URL"]) as r, open(f"{archive}.part", "wb") as f:
            shutil.copyfileobj(r, f)
        os.rename(f"{archive}.part", archive)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != p["VITAGL_SRC_SHA256"]:
        raise SystemExit(f"{archive}: sha256 {digest}, expected {p['VITAGL_SRC_SHA256']}")
    src = cache / "src" / f"vitaGL-{p['VITAGL_COMMIT']}"
    if not src.exists():
        tmp = pathlib.Path(tempfile.mkdtemp(dir=cache))
        with tarfile.open(archive) as t:
            t.extractall(tmp, filter="data")
        src.parent.mkdir(parents=True, exist_ok=True)
        os.rename(tmp / src.name, src)
        tmp.rmdir()
    return src / "source"


def build_tool() -> pathlib.Path:
    """Build glsl-translate from vitaGL's translator, our stand-ins and vita_glsl.cpp."""
    vgl = vitagl_source()
    src = BUILD_DIR / "src"
    if src.exists():
        shutil.rmtree(src)
    (src / "utils/preprocessor").mkdir(parents=True)
    (src / "shaders").mkdir()
    for name in ["glsl_utils.c", "glsl_utils.h"]:
        shutil.copy(vgl / "utils" / name, src / "utils")
    for f in (vgl / "utils/preprocessor").iterdir():
        shutil.copy(f, src / "utils/preprocessor")
    shutil.copy(vgl / "shaders/glsl_translator_hdr.h", src / "shaders")
    for name in ["shared.h", "vitaGL.h", "vitasdk.h", "main.cpp"]:
        shutil.copy(TOOL_DIR / name, src)
    shutil.copy(TOOL_DIR / "debug_utils.h", src / "utils")

    cc = os.environ.get("CC", "clang")
    cxx = os.environ.get("CXX", "clang++")
    objs = []
    jobs = [
        # as vita/CMakeLists.txt builds vitaGL: with uniform blocks (merc's bones) and textureSize
        ([cc, "-std=gnu11", *VITAGL_FLAGS], src / "utils/glsl_utils.c"),
        ([cxx, "-std=c++17"], src / "utils/preprocessor/preprocessor.cpp"),
        ([cxx, "-std=c++17"], src / "utils/preprocessor/expression.cpp"),
        ([cxx, "-std=c++17", f"-I{ROOT}"], src / "main.cpp"),
        ([cxx, "-std=c++17", f"-I{ROOT}"], ROOT / "game/graphics/opengl_renderer/vita_glsl.cpp"),
    ]
    for compiler, path in jobs:
        obj = BUILD_DIR / (path.stem + ".o")
        cmd = [*compiler, "-O1", "-w", f"-I{src}", "-c", str(path), "-o", str(obj)]
        subprocess.run(cmd, check=True)
        objs.append(str(obj))
    tool = BUILD_DIR / "glsl-translate"
    subprocess.run([cxx, *objs, "-o", str(tool)], check=True)
    return tool


def for_nvidia_cgc(cg: str) -> str:
    """vitaGL's header uses Sony's bit_cast and semantics, which NVIDIA's Cg spells differently."""
    cg = cg.replace(": INDEX;", ": VERTEXID;").replace(": INSTANCE;", ": INSTANCEID;")
    fixed = "#define GLFixedToFloat(fx) (fx)"
    cg = re.sub(r"^#define GLFixedToFloat\(fx\).*$", fixed, cg, flags=re.M)
    return cg.replace("bit_cast<int>(v)", "floatToRawIntBits(v)")


def run_cgc(cgc: str, files: list[pathlib.Path]) -> dict[str, str]:
    """Compile each .cg file with cgc. Returns the errors per file name."""
    with tempfile.TemporaryDirectory() as tmp:
        tmpdir = pathlib.Path(tmp)
        lines = []
        for f in files:
            (tmpdir / f.name).write_text(for_nvidia_cgc(f.read_text()))
            profile = "gp4vp" if ".vert." in f.name else "gp4fp"
            lines.append(
                f"echo '=== {f.name}'; \"$CGC\" -quiet -profile {profile} -entry main "
                f"{f.name} -o /dev/null 2>&1"
            )
        (tmpdir / "run.sh").write_text("\n".join(lines) + "\n")
        if cgc.startswith("ssh:"):
            host = cgc[4:]
            remote = subprocess.run(
                ["ssh", "-o", "BatchMode=yes", host, "mktemp -d"],
                capture_output=True,
                text=True,
                check=True,
            ).stdout.strip()
            files = [str(f) for f in tmpdir.iterdir()]
            subprocess.run(
                ["scp", "-q", "-o", "BatchMode=yes", *files, f"{host}:{remote}/"], check=True
            )
            script = (
                f"cd {shlex.quote(remote)} && CGC=$HOME/.cache/jak-vita-port/cg/usr/bin/cgc "
                f"sh run.sh; cd / && rm -rf {shlex.quote(remote)}"
            )
            output = subprocess.run(
                ["ssh", "-o", "BatchMode=yes", host, script], capture_output=True, text=True
            ).stdout
        else:
            output = subprocess.run(
                ["sh", "run.sh"],
                cwd=tmpdir,
                capture_output=True,
                text=True,
                env=dict(os.environ, CGC=cgc),
            ).stdout
    output_of: dict[str, str] = {}
    current = None
    for line in output.splitlines():
        if line.startswith("=== "):
            current = line[4:]
            continue
        if current and line.strip():
            output_of[current] = output_of.get(current, "") + line + "\n"
    # cgc's warnings don't fail the check
    return {f: out for f, out in output_of.items() if "error" in out}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("shaders", nargs="*", help="shader names (default: what Jak 1 draws)")
    parser.add_argument("--game", default="jak1")
    parser.add_argument("--cgc", help="cgc's path, or ssh:<host>")
    args = parser.parse_args()

    tool = build_tool()
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    prelude = SHADER_DIR / "prelude_vita.glsl"
    names = args.shaders or JAK1_SHADERS
    failed = {}
    cg_files = []
    for name in names:
        with tempfile.TemporaryDirectory() as tmp:
            sources = []
            for stage in ["vert", "frag"]:
                original = (SHADER_DIR / f"{name}.{stage}").read_text()
                text = check_shaders.substitute(original, stage, args.game)
                path = pathlib.Path(tmp) / f"{name}.{stage}"
                path.write_text(text)
                sources.append(str(path))
            result = subprocess.run(
                [str(tool), str(prelude), *sources, str(OUT_DIR / name)],
                capture_output=True,
                text=True,
            )
        if result.returncode != 0 or "error occurred" in result.stderr or "ERROR" in result.stderr:
            failed[name] = (result.stderr or result.stdout).strip()
            continue
        cg_files += [OUT_DIR / f"{name}.vert.cg", OUT_DIR / f"{name}.frag.cg"]

    if args.cgc:
        for file, err in run_cgc(args.cgc, cg_files).items():
            name = file.split(".")[0]
            failed[name] = failed.get(name, "") + f"{file}:\n{err}"

    for name in names:
        status = "FAIL" if name in failed else ("ok" if args.cgc else "translated")
        print(f"{status:10} {name}")
    for name, err in failed.items():
        print(f"\n--- {name}\n{err.strip()}")
    what = "compile with cgc" if args.cgc else "translate"
    passed = len(names) - len(failed)
    print(f"\n{passed}/{len(names)} {what}; output in {OUT_DIR.relative_to(ROOT)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
