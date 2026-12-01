"""A run of the Vita runtime in Vita3K that a script drives through the command channel.

Used by vita-platform.py. The runtime reads commands from ux0:data/opengoal/cmd/in.txt and appends
"> <command>" and its result to cmd/out.txt (game/vita/vita_commands.cpp); the files are on the
memory card of the Vita3K state folder ($OG_VITA3K_STATE, default $VITA3K_HOME/home-runtime).
"""

import os
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
VPK = ROOT / "out/build/Release-vita/game/opengoal.vpk"


def state_dir() -> pathlib.Path:
    home = os.environ.get("VITA3K_HOME")
    if not home:
        sys.exit("error: VITA3K_HOME isn't set (mise sets it)")
    return pathlib.Path(os.environ.get("OG_VITA3K_STATE", os.path.join(home, "home-runtime")))


def ux0() -> pathlib.Path:
    return state_dir() / "Library/Application Support/Vita3K/Vita3K/fs/ux0"


def data_dir() -> pathlib.Path:
    return ux0() / "data/opengoal"


class Session:
    """Vita3K running the runtime. Use as a context manager: it stops Vita3K on the way out."""

    def __init__(
        self,
        out: pathlib.Path,
        timeout: int = 600,
        vpk: pathlib.Path = VPK,
        screenshots: bool = False,
        game: str = "jak1",
    ):
        """screenshots: shot() takes a screenshot of Vita3K's window when asked. game: jak1 or jak2
        (its bundle, log/<game>.log)."""
        self.game = game
        self.out = out
        self.screenshots = screenshots
        self.trigger = None
        self.timeout = timeout
        self.vpk = vpk.resolve()
        self.data = data_dir()
        self.proc = None
        self.start_time = 0.0
        if not (self.data / f"out/{game}/iso/KERNEL.CGO").exists():
            sys.exit(f"error: no data bundle in {self.data}: run vita-data.py first")

    def __enter__(self):
        for f in ("cmd/in.txt", "cmd/out.txt", f"log/{self.game}.log", "log/boot.log"):
            (self.data / f).unlink(missing_ok=True)
        self.out.mkdir(parents=True, exist_ok=True)
        cmd = [
            str(ROOT / "vita/tools/vita3k-run.sh"),
            str(self.vpk),
            "--timeout",
            str(self.timeout),
            "--screenshot-at",
            "0",
            "--out",
            str(self.out),
            "--log",
            "ux0:data/opengoal/log/boot.log",
            "--log",
            f"ux0:data/opengoal/log/{self.game}.log",
        ]
        if self.screenshots:
            self.trigger = self.out / "shot-trigger"
            cmd += ["--screenshot-trigger", str(self.trigger)]
        env = dict(os.environ, OG_VITA3K_STATE=str(state_dir()))
        # a file, not a pipe: vita3k-run.sh prints the logs, more than a pipe holds. Next to the
        # output folder, which vita3k-run.sh empties when it starts.
        self.run_log = open(self.out.parent / f"{self.out.name}-run.txt", "w")
        self.proc = subprocess.Popen(cmd, env=env, stdout=self.run_log, stderr=subprocess.STDOUT)
        self.start_time = time.monotonic()
        return self

    def __exit__(self, *exc):
        self.stop()
        return False

    def elapsed(self) -> float:
        return time.monotonic() - self.start_time

    def alive(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def stop(self):
        if self.proc is None:
            return
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait()
        self.run_log.close()
        self.proc = None

    def shot(self) -> bool:
        """Asks vita3k-run.sh's layer for a screenshot of the window (screenshot-<n>.png in the
        output folder once Vita3K stops, n counting from 1); True once the layer took the ask."""
        if not self.trigger:
            return False
        self.trigger.touch()
        end = time.monotonic() + 10
        while self.trigger.exists() and time.monotonic() < end and self.alive():
            time.sleep(0.1)
        time.sleep(0.3)  # the layer saves it at the next present
        return not self.trigger.exists()

    def log(self) -> str:
        p = self.data / f"log/{self.game}.log"
        return p.read_text(errors="replace") if p.exists() else ""

    def wait_log(self, pattern: str, timeout: float) -> bool:
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.alive():
            if re.search(pattern, self.log()):
                return True
            time.sleep(0.5)
        return bool(re.search(pattern, self.log()))

    def command(self, line: str, timeout: float = 30) -> str:
        """Sends a command and returns its result (the lines after "> <command>")."""
        cmd_dir = self.data / "cmd"
        cmd_dir.mkdir(exist_ok=True)
        out = cmd_dir / "out.txt"
        before = out.stat().st_size if out.exists() else 0
        (cmd_dir / "in.txt").write_text(line + "\n")
        marker = f"> {line}\n"
        end = time.monotonic() + timeout
        while time.monotonic() < end and self.alive():
            # the runtime looks every frame for a second after a command, else six times a second
            time.sleep(0.03)
            if (cmd_dir / "in.txt").exists() or not out.exists():
                continue
            with open(out, "rb") as f:
                f.seek(before)
                new = f.read().decode(errors="replace")
            if marker in new:
                result = new.split(marker, 1)[1]
                if result.endswith("\n") and result.strip():
                    return result.split("\n> ", 1)[0].rstrip("\n")
        return "error no answer to " + line

    def wait_command(self, line: str, pattern: str, timeout: float, every: float = 2):
        """Repeats a command until its result matches pattern; returns the last result."""
        end = time.monotonic() + timeout
        result = ""
        while time.monotonic() < end and self.alive():
            result = self.command(line, timeout=max(5, end - time.monotonic()))
            if re.search(pattern, result):
                return result
            time.sleep(every)
        return result
