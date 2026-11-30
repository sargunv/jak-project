"""Boot Jak 1 on the Vita runtime in Vita3K without a display, and check how far it got.

Runs out/build/Release-vita/game/opengoal.vpk (mise run vita:runtime) with the data bundle
(mise run vita:data) in Vita3K, with its own state folder ($VITA3K_HOME/home-runtime, so it
doesn't share Vita3K's log and memory card with other Vita3K runs), and reads the game's log
(ux0:data/opengoal/log/jak1.log) back. It passes when the log shows the game reached a level:
by default the title screen's (GAMEPLAY: enter title), or with --place, a continue point started
through the command channel (see game/vita/vita_commands.cpp).

    python3 vita/scripts/vita-boot.py [--timeout 300] [--place training-start]
"""

import argparse
import os
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
VPK = ROOT / "out/build/Release-vita/game/opengoal.vpk"
OUT = ROOT / "out/vita/run/OGVT00010"


def state_dir() -> pathlib.Path:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    return pathlib.Path(
        os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime"))
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--timeout", type=int, default=300, help="seconds to let it run")
    ap.add_argument("--vpk", default=str(VPK))
    ap.add_argument(
        "--place", help="then start play at this continue point (command channel)"
    )
    ap.add_argument(
        "--expect",
        default=r"GAMEPLAY: enter title",
        help="regex in jak1.log that means the boot reached the title screen's level",
    )
    ap.add_argument(
        "--wait",
        type=float,
        default=0,
        help="seconds to wait at the title before starting play",
    )
    args = ap.parse_args()
    state = state_dir()
    env = dict(os.environ, OG_VITA3K_STATE=str(state))
    ux0 = state / "Library/Application Support/Vita3K/Vita3K/fs/ux0"
    data = ux0 / "data/opengoal"
    if not (data / "out/jak1/iso/KERNEL.CGO").exists():
        sys.exit(f"error: no data bundle in {data}: run mise run vita:data first")
    vpk = pathlib.Path(args.vpk).resolve()
    for f in (data / "cmd/in.txt", data / "cmd/out.txt"):
        f.unlink(missing_ok=True)
    cmd = [
        str(ROOT / "vita/tools/vita3k-run.sh"),
        str(vpk),
        "--timeout",
        str(args.timeout),
    ]
    cmd += ["--screenshot-at", "0", "--out", str(OUT)]
    cmd += [
        "--log",
        "ux0:data/opengoal/log/boot.log",
        "--log",
        "ux0:data/opengoal/log/jak1.log",
    ]
    start = time.monotonic()
    OUT.mkdir(parents=True, exist_ok=True)
    # a file, not a pipe: vita3k-run.sh prints the logs, more than a pipe holds
    run_log = os.open(
        OUT.parent / "OGVT00010-run.txt", os.O_WRONLY | os.O_CREAT | os.O_TRUNC
    )
    proc = subprocess.Popen(
        cmd, env=env, stdout=run_log, stderr=subprocess.STDOUT, text=True
    )
    live = data / "log/jak1.log"
    booted_at = None
    level = None
    sent = 0.0
    while proc.poll() is None:
        time.sleep(1)
        text = live.read_text(errors="replace") if live.exists() else ""
        if booted_at is None and re.search(args.expect, text):
            booted_at = time.monotonic() - start
            print(f"{booted_at:.0f} s: {args.expect}")
            if not args.place:
                break
            (data / "cmd").mkdir(exist_ok=True)
            time.sleep(args.wait)
            (data / "cmd/in.txt").write_text(f"start {args.place}\n")
            sent = time.monotonic()
        if booted_at is not None and args.place:
            out = data / "cmd/out.txt"
            results = out.read_text(errors="replace") if out.exists() else ""
            m = re.findall(
                r"ok level #x[0-9a-f]+ symbol (\S+) target-state (.*)", results
            )
            if results.rstrip().endswith("busy a level is loading, try again"):
                # sent while a level loads: again, once the command file is taken
                if not (data / "cmd/in.txt").exists():
                    with open(out, "a") as f:
                        f.write("(resent)\n")
                    (data / "cmd/in.txt").write_text(f"start {args.place}\n")
                    sent = time.monotonic()
                continue
            if m and m[-1][0] != "#f" and "target" in m[-1][1]:
                level = m[-1]
                print(
                    f"{time.monotonic() - start:.0f} s: in level {level[0]}, {level[1]}"
                )
                break
            if time.monotonic() - sent > 5 and not (data / "cmd/in.txt").exists():
                (data / "cmd/in.txt").write_text("level\n")
                sent = time.monotonic()
    if proc.poll() is None:
        # done early: stop this VPK's Vita3K (vita3k-run.sh then collects the logs)
        subprocess.run(["pkill", "-TERM", "-f", f"Vita3K.*{vpk}"])
    proc.wait()
    os.close(run_log)
    run_out = (OUT.parent / "OGVT00010-run.txt").read_text(errors="replace")
    took = time.monotonic() - start
    log = OUT / "jak1.log"
    text = log.read_text(errors="replace") if log.exists() else ""
    boot = (
        (OUT / "boot.log").read_text(errors="replace")
        if (OUT / "boot.log").exists()
        else ""
    )
    for line in boot.splitlines():
        if (
            "heartbeat" not in line
            and "IOP threads" not in line
            and "[trace]" not in line
        ):
            print(f"boot.log: {line}")
    for b in re.findall(r"\[vita\] call to .*", text)[:10]:
        print(f"jak1.log: {b}")
    objs = len(re.findall(r"link finish: ", text))
    print(
        f"Vita3K ran {took:.0f} s; {objs} objects linked; log in {OUT.relative_to(ROOT)}"
    )
    ok = booted_at is not None and (not args.place or level is not None)
    if ok:
        print(
            "OK" + (f": {args.place} reached, level {level[0]}" if args.place else "")
        )
        return 0
    tail = [line for line in text.splitlines() if "OVERLORD" not in line][-15:]
    print("\n".join(tail))
    print(run_out[-2000:])
    print(
        "FAIL: "
        + ("no '" + args.expect + "' in the log" if booted_at is None else "no level")
    )
    return 1


if __name__ == "__main__":
    sys.exit(main())
