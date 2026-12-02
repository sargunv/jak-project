"""Build the Vita data bundle for a game and copy it where the Vita runtime reads it.

The Vita runtime reads ux0:data/opengoal: out/jak1/iso (the game's CGO and DGO files, built from
the ISO on a desktop, and its text, music and streams), out/jak1/fr3 (the renderer's levels), and
the disc's save icon (iso_data/jak1/DRIVERS/SAVEGAME.ICO) for the memory card. The objects inside
must be the ones vita/scripts/vita-goal2c.py translated to C, since the runtime
finds each function in them at its offset, so both come from the same out/jak1.

On Vita3K's memory card it also puts libshacccg.suprx in ur0:data, copied from the default Vita3K
state's (docs/vita/README.md), for the renderer's shaders.

By default the bundle goes onto the memory card of the Vita3K state folder vita/tools/vita3k-run.sh
uses ($OG_VITA3K_STATE, or $VITA3K_HOME/home: .../fs/ux0/data/opengoal),
cloned (APFS) rather than copied when it can. --dest puts it in a folder instead, to copy to a Vita
(ux0:data/opengoal over FTP or USB).

    python3 vita/scripts/vita-data.py [--game jak1|jak2|jak3] [--dest DIR] [--args "..."]

--game jak2 bundles out/jak2 instead (both games' bundles can sit in the same folder). --args
writes the runtime's command line there (see game/vita/vita_platform.h): args.txt for Jak 1,
args-jak2.txt for Jak 2.
"""

import argparse
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]


def vita3k_ux0() -> pathlib.Path:
    """The memory card of the Vita3K state folder vita3k-run.sh uses (OG_VITA3K_STATE)."""
    state = os.environ.get("OG_VITA3K_STATE")
    if not state:
        home = os.environ.get("VITA3K_HOME")
        if not home:
            sys.exit("error: VITA3K_HOME isn't set (mise sets it), or pass --dest")
        state = os.path.join(home, "home")
    return pathlib.Path(state) / "Library/Application Support/Vita3K/Vita3K/fs/ux0"


def copy_tree(src: pathlib.Path, dst: pathlib.Path) -> None:
    """Mirror src into dst: files that differ in size or time are replaced, extra ones removed."""
    dst.mkdir(parents=True, exist_ok=True)
    keep = set()
    for f in sorted(src.iterdir()):
        if not f.is_file():
            continue
        keep.add(f.name)
        t = dst / f.name
        st = f.stat()
        if (
            t.exists()
            and t.stat().st_size == st.st_size
            and t.stat().st_mtime >= st.st_mtime
        ):
            continue
        t.unlink(missing_ok=True)
        # cp -c clones on APFS (no space, instant); fall back to a copy
        if sys.platform == "darwin":
            if (
                subprocess.run(
                    ["cp", "-c", "-p", str(f), str(t)], check=False
                ).returncode
                == 0
            ):
                continue
        shutil.copy2(f, t)
    for t in dst.iterdir():
        if t.is_file() and t.name not in keep:
            t.unlink()


EMULATOR_ENV = "OG_VITA_BATCH_SPAN=1023\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument(
        "--dest", help="folder for the bundle (default: Vita3K's ux0:data/opengoal)"
    )
    ap.add_argument("--args", help="write args.txt with this runtime command line")
    ap.add_argument("--game", choices=["jak1", "jak2", "jak3"], default="jak1")
    args = ap.parse_args()
    game = args.game
    iso = ROOT / f"out/{game}/iso"
    if not (iso / "KERNEL.CGO").exists():
        sys.exit(
            f"error: no game data in {iso}: run mise run desktop:extract {game} <iso> first"
        )
    dest = pathlib.Path(args.dest) if args.dest else vita3k_ux0() / "data/opengoal"
    copy_tree(iso, dest / f"out/{game}/iso")
    fr3 = ROOT / f"out/{game}/fr3"
    if (fr3 / "GAME.fr3").exists():
        copy_tree(fr3, dest / f"out/{game}/fr3")
    else:
        print(f"warning: no levels in {fr3}: the renderer will draw nothing")
    if not args.dest:
        shacccg = vita3k_ux0().parent / "ur0/data/libshacccg.suprx"
        default = (
            pathlib.Path(os.environ.get("VITA3K_HOME", ""))
            / "home/Library/Application Support/Vita3K/Vita3K/fs/ur0/data/libshacccg.suprx"
        )
        if not shacccg.exists() and default.exists():
            shacccg.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(default, shacccg)
        if not shacccg.exists():
            print("warning: no libshacccg.suprx in Vita3K: the renderer can't compile shaders")
        # Vita3K only (the runtime reads it before env.txt): draws span at most 1024 vertices.
        # Without memory mapping (MoltenVK) Vita3K copies each draw's vertices into a 64 MB ring
        # per scene and skips the draws that don't fit (vitagl_compat.cpp, batch_span); a Vita
        # reads them in place and keeps 16-bit batches' 65536.
        (dest / "emulator-env.txt").write_text(EMULATOR_ENV)
    # The disc's save icon, which the runtime copies into the save folder on the memory card
    # (game/kernel/common/kmemcard.cpp), as Android's installer keeps it with the disc files
    icon = ROOT / f"iso_data/{game}/DRIVERS/SAVEGAME.ICO"
    if icon.exists():
        shutil.copy2(icon, dest / f"out/{game}/iso/SAVEGAME.ICO")
    else:
        print(f"no {icon.relative_to(ROOT)}: saves on the memory card get no icon")
    assets = ROOT / "game/assets/sdl_controller_db.txt"
    if assets.exists():
        (dest / "game/assets").mkdir(parents=True, exist_ok=True)
        shutil.copy2(assets, dest / "game/assets" / assets.name)
    args_file = dest / ("args.txt" if game == "jak1" else f"args-{game}.txt")
    if args.args is not None:
        args_file.write_text(args.args + "\n")
    elif args_file.exists():
        args_file.unlink()
    bundle = [f for d in ("iso", "fr3") for f in (dest / f"out/{game}" / d).glob("*")]
    files = len(bundle)
    size = sum(f.stat().st_size for f in bundle)
    print(f"data bundle: {files} files, {size / (1 << 20):.0f} MB in {dest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
