"""Compare two audio dumps of the same place in the game (gk --audio-dump), such as desktop and Vita

    uv run --no-project --with numpy==2.3.5 python vita/scripts/audio-compare.py a.wav b.wav

Each WAV has a .events.txt next to it (the sounds the mixer started, see
game/sound/989snd/output_dump.h). The two dumps are aligned on the first sound both start (by
default the first one in a's events: the title's music), refined by cross-correlating the waveforms
within --search ms, and compared over --seconds from there:

- level: RMS of each in dBFS, and their difference;
- spectrum: the correlation of their log band energies (40 bands, 50 Hz to 16 kHz, 43 ms frames),
  1.0 for the same sound; and the mean difference of those energies in dB;
- long-term spectrum: the same for each band's energy over the whole window, which doesn't depend
  on when each sound played (the title's ambient sounds play at random times);
- waveform: the normalized correlation of the samples at the best lag (only high when the mixer's
  ticks line up too);
- sounds: the sounds each started in that window, in order, and how many of a's b started too,
  within --tolerance seconds of the same time.

Prints a report (and --json writes it). Exits non-zero when --min-spectrum is given and the
spectrum correlation is below it, or when b is silent.
"""

import argparse
import itertools
import json
import pathlib
import sys
import wave

import numpy as np

RATE = 48000


def load(path: pathlib.Path) -> np.ndarray:
    with wave.open(str(path), "rb") as w:
        if w.getframerate() != RATE or w.getnchannels() != 2 or w.getsampwidth() != 2:
            sys.exit(f"error: {path} isn't 48 kHz 16-bit stereo")
        n = w.getnframes()
        raw = w.readframes(n)
    # a dump cut short (killed run) may hold more data than its header says, or less
    data = np.frombuffer(raw[: len(raw) // 4 * 4], dtype="<i2").reshape(-1, 2)
    return data.astype(np.float64) / 32768.0


def events(path: pathlib.Path) -> list[tuple[float, str]]:
    stem = str(path).removesuffix(".wav")
    ev = pathlib.Path(stem + ".events.txt")
    out = []
    if ev.exists():
        for line in ev.read_text().splitlines():
            t, _, what = line.partition(" ")
            out.append((float(t), what))
    return out


def band_energies(mono: np.ndarray) -> np.ndarray:
    """Log energies (dB) of 40 log-spaced bands per 2048-sample frame, hop 1024."""
    win = 2048
    hop = 1024
    frames = max(0, (len(mono) - win) // hop + 1)
    if frames == 0:
        return np.zeros((0, 40))
    idx = np.arange(win)[None, :] + hop * np.arange(frames)[:, None]
    spec = np.abs(np.fft.rfft(mono[idx] * np.hanning(win)[None, :], axis=1)) ** 2
    freqs = np.fft.rfftfreq(win, 1 / RATE)
    edges = np.geomspace(50, 16000, 41)
    bands = np.stack(
        [
            spec[:, (freqs >= lo) & (freqs < hi)].sum(axis=1)
            for lo, hi in itertools.pairwise(edges)
        ],
        axis=1,
    )
    return 10 * np.log10(bands + 1e-10)


def rms_db(x: np.ndarray) -> float:
    r = float(np.sqrt(np.mean(x**2))) if len(x) else 0.0
    return 20 * np.log10(r) if r > 0 else -120.0


def best_lag(a: np.ndarray, b: np.ndarray, search: int) -> tuple[int, float]:
    """The lag of b against a (b[i + lag] ~ a[i]) within +-search samples, by FFT correlation."""
    n = min(len(a), len(b) - 2 * search)
    if n <= 0:
        return 0, 0.0
    seg_a = a[:n]
    seg_b = b[: n + 2 * search]
    size = 1 << int(np.ceil(np.log2(len(seg_a) + len(seg_b))))
    corr = np.fft.irfft(
        np.fft.rfft(seg_b, size) * np.conj(np.fft.rfft(seg_a, size)), size
    )[: 2 * search + 1]
    k = int(np.argmax(corr))
    seg = seg_b[k : k + n]
    denom = np.sqrt(np.sum(seg_a**2) * np.sum(seg**2))
    return k - search, float(corr[k] / denom) if denom > 0 else 0.0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("a", type=pathlib.Path, help="reference dump (desktop)")
    ap.add_argument("b", type=pathlib.Path, help="dump to check (Vita)")
    ap.add_argument(
        "--align",
        help="event to align on, such as 'play b3 0' (default: a's first play)",
    )
    ap.add_argument("--seconds", type=float, default=30, help="how long to compare")
    ap.add_argument("--search", type=float, default=200, help="lag search, in ms")
    ap.add_argument("--tolerance", type=float, default=1.0, help="sound timing, in s")
    ap.add_argument("--min-spectrum", type=float, help="fail below this correlation")
    ap.add_argument("--json", type=pathlib.Path, help="write the report here too")
    args = ap.parse_args()

    a, b = load(args.a), load(args.b)
    ea, eb = events(args.a), events(args.b)
    # sounds 989snd starts, and the overlord's VAG streams
    plays_a = [(t, w) for t, w in ea if w.startswith(("play ", "vag "))]
    plays_b = [(t, w) for t, w in eb if w.startswith(("play ", "vag "))]
    first = [w for _, w in plays_a if w.startswith("play ")]
    align = args.align or (first[0] if first else None)
    ta = next((t for t, w in ea if w == align), None)
    tb = next((t for t, w in eb if w == align), None)
    if ta is None or tb is None:
        print(f"no '{align}' in both event lists: aligning from the start")
        ta = tb = 0.0
    start_a = int(ta * RATE)
    start_b = int(tb * RATE)
    n = int(args.seconds * RATE)
    search = int(args.search * RATE / 1000)
    mono_a = a.mean(axis=1)
    mono_b = b.mean(axis=1)
    seg_a = mono_a[start_a : start_a + n]
    lag, wave_corr = best_lag(
        seg_a, mono_b[max(0, start_b - search) : start_b + n + search], search
    )
    if start_b - search < 0:
        lag -= search - start_b
    start_b += lag
    seg_b = mono_b[max(0, start_b) : max(0, start_b) + n]
    m = min(len(seg_a), len(seg_b))
    seg_a, seg_b = seg_a[:m], seg_b[:m]

    ba, bb = band_energies(seg_a), band_energies(seg_b)
    k = min(len(ba), len(bb))
    ba, bb = ba[:k], bb[:k]
    # bands with sound in either (above -80 dB), so silence doesn't count as a match
    mask = (ba > -80) | (bb > -80)
    spec_corr = float(np.corrcoef(ba[mask], bb[mask])[0, 1]) if mask.sum() > 2 else 0.0
    spec_diff = float(np.mean(np.abs(ba[mask] - bb[mask]))) if mask.any() else 0.0
    # the long-term spectrum: each band's mean energy over the window, which doesn't depend on
    # when each sound played
    la = 10 * np.log10(np.mean(10 ** (ba / 10), axis=0) + 1e-10) if k else np.zeros(40)
    lb = 10 * np.log10(np.mean(10 ** (bb / 10), axis=0) + 1e-10) if k else np.zeros(40)
    ltas_corr = float(np.corrcoef(la, lb)[0, 1]) if k else 0.0
    ltas_diff = float(np.mean(np.abs(la - lb))) if k else 0.0

    def window(plays, t0):
        return [(round(t - t0, 3), w) for t, w in plays if 0 <= t - t0 < m / RATE]

    wa = window(plays_a, start_a / RATE)
    wb = window(plays_b, start_b / RATE)
    used = [False] * len(wb)
    matched = 0
    for t, w in wa:
        for i, (t2, w2) in enumerate(wb):
            if not used[i] and w2 == w and abs(t2 - t) <= args.tolerance:
                used[i] = True
                matched += 1
                break

    report = {
        "a": str(args.a),
        "b": str(args.b),
        "align": align,
        "align_a_s": round(start_a / RATE, 3),
        "align_b_s": round(start_b / RATE, 3),
        "lag_ms": round(lag * 1000 / RATE, 1),
        "compared_s": round(m / RATE, 2),
        "rms_a_dbfs": round(rms_db(seg_a), 2),
        "rms_b_dbfs": round(rms_db(seg_b), 2),
        "spectrum_corr": round(spec_corr, 4),
        "spectrum_mean_diff_db": round(spec_diff, 2),
        "long_term_spectrum_corr": round(ltas_corr, 4),
        "long_term_spectrum_mean_diff_db": round(ltas_diff, 2),
        "waveform_corr": round(wave_corr, 4),
        "sounds_a": len(wa),
        "sounds_b": len(wb),
        "sounds_matched": matched,
        "vag_a": sum(1 for _, w in wa if w.startswith("vag ")),
        "vag_b": sum(1 for _, w in wb if w.startswith("vag ")),
        "loads_a": [w for _, w in ea if w.startswith("load ")],
        "loads_b": [w for _, w in eb if w.startswith("load ")],
    }
    for key, value in report.items():
        if not key.startswith("loads"):
            print(f"{key}: {value}")
    for name, sounds in (("a", wa), ("b", wb)):
        listed = " ".join(f"{t}:{w}" for t, w in sounds[:12])
        more = f" ... ({len(sounds)} in all)" if len(sounds) > 12 else ""
        print(f"sounds in {name}: {listed}{more}")
    if args.json:
        report["sounds_a_list"] = wa
        report["sounds_b_list"] = wb
        args.json.write_text(json.dumps(report, indent=2))
    if report["rms_b_dbfs"] < -90:
        print("FAIL: b is silent")
        return 1
    if args.min_spectrum is not None and spec_corr < args.min_spectrum:
        print(f"FAIL: spectrum correlation {spec_corr:.3f} < {args.min_spectrum}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
