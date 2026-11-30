"""Compare two screenshots of the same frame and print how far apart they are.

    uv run --no-project --with pillow==12.1.0 python vita/scripts/image-diff.py a.png b.png

Prints the mean absolute difference per channel (0-255), the PSNR in dB, and the share of pixels
whose largest channel difference is over 8 and over 32. With --resize, the second image is scaled
to the first's size first (bilinear), for screenshots taken at different resolutions. Exits
non-zero when --max-mean is given and the mean difference is above it.
"""

import argparse
import json
import math
import sys

from PIL import Image, ImageChops, ImageStat


def compare(a: Image.Image, b: Image.Image) -> dict:
    diff = ImageChops.difference(a, b)
    stat = ImageStat.Stat(diff)
    mean = sum(stat.mean) / 3
    mse = sum(stat.rms[i] ** 2 for i in range(3)) / 3
    psnr = float("inf") if mse == 0 else 10 * math.log10(255**2 / mse)
    # largest channel difference per pixel
    r, g, b2 = diff.split()
    peak = ImageChops.lighter(ImageChops.lighter(r, g), b2)
    hist = peak.histogram()
    total = a.width * a.height
    over8 = sum(hist[9:]) / total
    over32 = sum(hist[33:]) / total
    return {
        "mean": round(mean, 3),
        "psnr": round(psnr, 2) if psnr != float("inf") else "inf",
        "over8": round(over8, 5),
        "over32": round(over32, 5),
    }, diff


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("a")
    parser.add_argument("b")
    parser.add_argument("--diff", help="write the difference image, amplified 4 times")
    parser.add_argument("--resize", action="store_true")
    parser.add_argument("--max-mean", type=float)
    args = parser.parse_args()
    a = Image.open(args.a).convert("RGB")
    b = Image.open(args.b).convert("RGB")
    if a.size != b.size:
        if not args.resize:
            print(f"sizes differ: {a.size} {b.size} (use --resize)", file=sys.stderr)
            return 2
        b = b.resize(a.size, Image.BILINEAR)
    result, diff = compare(a, b)
    print(json.dumps(result))
    if args.diff:
        diff.point(lambda v: min(255, v * 4)).save(args.diff)
    if args.max_mean is not None and result["mean"] > args.max_mean:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
