#!/usr/bin/env python3
"""Draw a plain side-view box magazine with a knurled anti-slip panel.

Used for weapons whose only magazine photo is not a straight side view (AA-12).
The importer treats the PNG like any other `mag.image`.

    python3 tools/draw_box_mag.py assets/weapons/user/aa12-mag-drawn.png --size 56 162
"""
from __future__ import annotations

import argparse

from PIL import Image, ImageDraw

SS = 4   # supersample, downscaled with LANCZOS at the end


def draw(w: int, h: int, base=(84, 88, 96), out_path: str = "mag.png") -> None:
    W, H = w * SS, h * SS
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r = 3 * SS
    dark = tuple(max(0, c - 22) for c in base)
    light = tuple(min(255, c + 30) for c in base)

    # body + floor plate (slightly wider, at the bottom)
    d.rounded_rectangle([0, 6 * SS, W - 1, H - 1], radius=r, fill=base, outline=dark, width=SS)
    d.rounded_rectangle([0, H - 9 * SS, W - 1, H - 1], radius=r, fill=dark)
    # feed lips: narrower step at the top
    d.rectangle([5 * SS, 0, W - 6 * SS, 7 * SS], fill=dark)
    # top-left bevel highlight
    d.line([(SS, 7 * SS), (SS, H - 10 * SS)], fill=light, width=SS)
    d.line([(SS, 7 * SS), (W - 2 * SS, 7 * SS)], fill=light, width=SS)

    # inset knurled panel
    px0, py0, px1, py1 = 7 * SS, 16 * SS, W - 8 * SS, H - 16 * SS
    d.rounded_rectangle([px0, py0, px1, py1], radius=2 * SS, fill=dark)
    panel = Image.new("RGBA", (px1 - px0, py1 - py0), (0, 0, 0, 0))
    pd = ImageDraw.Draw(panel)
    step = 11 * SS                               # coarse enough to survive the ~1/4 downscale
    pw, ph = panel.size
    for k in range(-ph, pw + ph, step):          # diamond knurl: two diagonal line sets
        pd.line([(k, 0), (k + ph, ph)], fill=light + (200,), width=3 * SS)
        pd.line([(k + ph, 0), (k, ph)], fill=(28, 30, 35, 220), width=3 * SS)
    mask = Image.new("L", panel.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([SS, SS, pw - SS - 1, ph - SS - 1], radius=2 * SS, fill=255)
    im.paste(panel, (px0, py0), Image.composite(panel.getchannel("A"), mask, mask))
    d.rounded_rectangle([px0, py0, px1, py1], radius=2 * SS, outline=(25, 27, 31), width=SS)

    im.resize((w, h), Image.LANCZOS).save(out_path)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--size", nargs=2, type=int, default=[56, 162])
    a = ap.parse_args()
    draw(a.size[0], a.size[1], out_path=a.out)


if __name__ == "__main__":
    main()
