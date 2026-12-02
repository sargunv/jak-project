"""Walk every Jak 1 level with the display: a frame of each in Vita3K next to the desktop's.

    mise run vita:walk                          # one continue point per level
    mise run vita:walk --places misty-start,sunken-start --frame 1600

For each level's first continue point (level-info.gc's order, as vita:suite), runs vita-frame.py:
both games jump there deterministically and draw the same frame (--frame), the Vita's in Vita3K
with the display, the desktop's in render-replay at the Vita's size. Then it puts them side by
side, desktop on the left, in out/vita/walk/sheet.png, with each pair's mean difference and PSNR
and the renderers' alone (the Vita's frame against its own capture drawn on the desktop), and
writes walk.json and a Markdown table (walk.md) of the numbers.

A level fails when the Vita didn't draw the frame, logged an OpenGL error, or when there's no
desktop frame to compare. When the game itself had blacked out the screen in the Vita's frame (its
capture's display alpha is 0, as during a continue's fade; vita-frame.py's "blackout"), the place
is drawn again BLACKOUT_LATER frames on. --sheet-only rebuilds the sheet from the last runs.

--game jak2 (or jak3) walks one place per level of goal2c-mixed.py's Jak 2 (or 3) suite, into
out/vita/walk-jak2/ (walk-jak3/).
"""

import argparse
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / "out/vita/walk"
sys.path.insert(0, str(ROOT / "vita/scripts"))
suite = __import__("vita-suite")


# vita-frame.py's comparison of the Vita's frame with the same frame drawn by the desktop's
# renderer (from the Vita's capture): the renderers alone, whatever frame the game built
RENDERERS = "vita_vs_desktop_render_of_vita_frame"
# frames on to draw a place again whose frame the game had blacked out (snow-start at 1600: with
# the display the Vita's game is in a continue's fade there, at 2400 it shows the level)
BLACKOUT_LATER = 800


GAME = "jak1"
# Jak 2's frames are in out/vita/frame/jak2/ (vita-frame.py --game)
FRAME_DIR = {"jak1": "", "jak2": "jak2/", "jak3": "jak3/"}


def default_places() -> list[str]:
    seen: dict[str, str] = {}
    places = suite.places()
    if GAME in ("jak2", "jak3"):
        # the suite's places: each level's -start, the intro, the title (vita-suite.py)
        wanted = set(suite.suite_places_jak2())
        # (not game-start: a jump while the title's intro scene plays dies in that scene's
        # cleanup, vita-suite.py; prison-start is the same level)
        places = [p for p in places if p[0] in wanted - {"game-start"} and "-debug" not in p[0]]
    for place, level, _ in places:
        seen.setdefault(level, place)
    return list(seen.values())


def frame_dir(place: str, frame: int) -> pathlib.Path:
    return ROOT / "out/vita/frame" / f"{FRAME_DIR[GAME]}{place}-{frame}"


def run_place(place: str, frame: int, timeout: int) -> dict:
    log = OUT / f"{place}.log"
    cmd = [sys.executable, str(ROOT / "vita/scripts/vita-frame.py"), "--place", place]
    cmd += ["--frame", str(frame), "--timeout", str(timeout), "--game", GAME]
    with open(log, "w") as f:
        code = subprocess.run(
            cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, check=False
        ).returncode
    report_path = frame_dir(place, frame) / "report.json"
    report = json.loads(report_path.read_text()) if report_path.exists() else {}
    report["exit"] = code
    report["frame"] = frame
    return report


def verdict(report: dict) -> str:
    vita = report.get("vita", {})
    if not vita.get("drawn"):
        return "not drawn"
    if vita.get("opengl_errors"):
        return "OpenGL errors"
    if "vita_vs_desktop" not in report:
        return "no desktop frame"
    return "ok"


def sheet(places: list[str], frame: int, reports: dict) -> None:
    from PIL import Image, ImageDraw

    w, h, label = 480, 272, 22
    img = Image.new("RGB", (2 * w, len(places) * (h + label)), (24, 24, 24))
    draw = ImageDraw.Draw(img)
    for row, place in enumerate(places):
        y = row * (h + label)
        r = reports.get(place, {})
        d = frame_dir(place, r.get("frame", frame))
        for col, name in enumerate(["desktop.png", "vita.png"]):
            p = d / name
            if p.exists():
                img.paste(
                    Image.open(p).convert("RGB").resize((w, h)), (col * w, y + label)
                )
        m = r.get("vita_vs_desktop", {})
        rr = r.get(RENDERERS, {})
        text = f"{place} ({r.get('frame', frame)}): desktop | Vita3K   {verdict(r)}"
        if m:
            text += f"   vs desktop: mean {m['mean']}, PSNR {m['psnr']} dB"
        if rr:
            text += f"   renderers alone: PSNR {rr['psnr']} dB"
        draw.text((6, y + 5), text, fill=(235, 235, 235))
    img.save(OUT / "sheet.png")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--game", choices=["jak1", "jak2", "jak3"], default="jak1")
    ap.add_argument("--places", default="", help="comma-separated continue points")
    ap.add_argument("--frame", type=int, default=1600)
    ap.add_argument(
        "--timeout", type=int, default=500, help="seconds Vita3K may run per level"
    )
    ap.add_argument("--sheet-only", action="store_true")
    args = ap.parse_args()
    global GAME, OUT
    GAME = suite.GAME = args.game
    if GAME != "jak1":
        OUT = ROOT / f"out/vita/walk-{GAME}"
    places = [p for p in args.places.split(",") if p] or default_places()
    OUT.mkdir(parents=True, exist_ok=True)
    walk_json = OUT / "walk.json"
    reports = json.loads(walk_json.read_text()) if walk_json.exists() else {}
    if not args.sheet_only:
        for place in places:
            r = run_place(place, args.frame, args.timeout)
            if r.get("vita", {}).get("blackout"):
                print(f"{place:24} blacked out at {args.frame}, again later", flush=True)
                r = run_place(place, args.frame + BLACKOUT_LATER, args.timeout)
                r["blackout_at"] = args.frame
            reports[place] = r
            m = r.get("vita_vs_desktop", {})
            print(f"{place:24} {verdict(r):16} {m.get('psnr', '-')} dB", flush=True)
            walk_json.write_text(json.dumps(reports, indent=2) + "\n")
    sheet(places, args.frame, reports)
    lines = [
        "| Place | Frame | Result | Mean | PSNR | > 32 | Renderers alone | Skipped draws "
        "| Vita3K s |",
        "| --- | --: | --- | --: | --: | --: | --: | --: | --: |",
    ]
    for place in places:
        r = reports.get(place, {})
        m = r.get("vita_vs_desktop", {})
        rr = r.get(RENDERERS, {})
        over = f"{100 * m['over32']:.1f}%" if m else "-"
        secs = r.get("vita", {}).get("vita3k_seconds", "-")
        skipped = r.get("vita", {}).get("vita3k_skipped_draws", "-")
        lines.append(
            f"| `{place}` | {r.get('frame', args.frame)} | {verdict(r)} | {m.get('mean', '-')} "
            f"| {m.get('psnr', '-')} "
            f"| {over} | {rr.get('psnr', '-')} | {skipped} | {secs} |"
        )
    (OUT / "walk.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"Sheet: {(OUT / 'sheet.png').relative_to(ROOT)}")
    return 0 if all(verdict(reports.get(p, {})) == "ok" for p in places) else 1


if __name__ == "__main__":
    sys.exit(main())
