#!/usr/bin/env python3
"""Gate a pixel-art TRS GIF: format, loop, seam, exact palette, size.

Ported from the TRS-114 pipeline `check_gif.py`. This is the replacement
legibility gate for the TRS Pixel Lab GIFs: it checks the delivered file's
format, frame delay, loop, palette, loop seam and size, while legibility is
checked by the visual review checklist in assets/gifs/README.md.

Usage:
    python scripts/check-gif.py <gif> <palette.json> <w> <h> <dur_s> [fps]

`palette.json` is the icon-derived palette document (its `capture_palette`
array holds `{"hex": "#RRGGBB"}` entries). Requires Pillow and numpy.
Prints the gate result as JSON and exits 0 only when `ok` is true.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image


def check(
    gif_path: Path,
    palette_json: Path,
    expect_w: int,
    expect_h: int,
    expect_dur: float,
    expect_fps: float = 20.0,
    max_mb: float = 5.0,
) -> dict:
    pal_doc = json.loads(palette_json.read_text(encoding="utf-8"))
    allowed = {
        tuple(int(c["hex"][i : i + 2], 16) for i in (1, 3, 5))
        for c in pal_doc["capture_palette"]
    }
    delays: list[int] = []
    colors: set[tuple[int, int, int]] = set()
    first = last = None
    with Image.open(gif_path) as im:
        w, h = im.size
        n = im.n_frames
        loop = im.info.get("loop")
        for i in range(n):
            im.seek(i)
            delays.append(im.info.get("duration", 0))
            pixels = im.convert("RGB")
            rgb = np.array(pixels)
            if i == 0:
                first = rgb
            if i == n - 1:
                last = rgb
            for _cnt, c in pixels.getcolors(maxcolors=1_000_000) or []:
                colors.add(c)
    avg_ms = sum(delays) / len(delays)
    fps = 1000.0 / avg_ms if avg_ms else 0.0
    dur = sum(delays) / 1000.0
    seam = int(np.abs(first.astype(int) - last.astype(int)).max())
    size_bytes = gif_path.stat().st_size
    result = {
        "file": str(gif_path),
        "width": w,
        "height": h,
        "frames": n,
        "fps": round(fps, 3),
        "duration_s": dur,
        "loop": loop,
        "delay_ms": sorted(set(delays)),
        "uniform_delay": len(set(delays)) == 1,
        "bytes": size_bytes,
        "colors": len(colors),
        "palette_exact": colors <= allowed,
        "non_palette_colors": [
            ("#%02X%02X%02X" % c) for c in sorted(colors - allowed)
        ][:10],
        "seam_max_diff": seam,
    }
    checks = {
        "size": (w, h) == (expect_w, expect_h),
        "duration": abs(dur - expect_dur) < 0.051,
        "fps": abs(fps - expect_fps) < 0.05,
        "uniform_delay": len(set(delays)) == 1,
        "loop_forever": loop == 0,
        "exact_palette": colors <= allowed,
        "seam_identical": seam == 0,
        "budget_5mb": size_bytes <= max_mb * 1_000_000,
    }
    result["checks"] = checks
    result["ok"] = all(checks.values())
    return result


def main(argv: list[str]) -> int:
    args = argv[1:]
    if len(args) < 6:
        print(
            "usage: check-gif.py <gif> <palette.json> <w> <h> <dur_s> [fps]",
            file=sys.stderr,
        )
        return 2
    result = check(
        Path(args[0]),
        Path(args[1]),
        int(args[2]),
        int(args[3]),
        float(args[4]),
        float(args[5]) if len(args) > 5 else 20.0,
    )
    print(json.dumps(result, indent=2))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
