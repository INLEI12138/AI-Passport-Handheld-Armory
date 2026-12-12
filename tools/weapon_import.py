#!/usr/bin/env python3
"""Weapon importer for the AI Passport weapon simulator.

Reads assets/weapons/weapons.json, turns every weapon picture into the layers the
firmware animates (body, magazine, optional slide, muzzle flash), and writes:

  main/generated/weapon_data.c      RGB565A8 bitmaps + weapon table (do not edit)
  main/generated/app_font_*.c       Chinese font subsets covering every UI string
  main/generated/font_charset.txt   characters baked into the fonts
  <preview>/<id>-layers.png         how the picture was split (check the boxes!)
  <preview>/<id>-anim.gif           firing + reload animation as on the device

Only the magazine box is required per weapon (you frame it by hand). The
background is removed automatically when the picture has no transparency, the
muzzle is found at the right-most solid pixels, and the ejection port defaults to
the slide (or the receiver top above the magazine). Every automatic value can be
overridden in the manifest. Coordinates are pixels of the *original* picture.

Usage:
    python3 tools/weapon_import.py                 # regenerate everything
    python3 tools/weapon_import.py --no-anim       # skip the GIF preview
Requires: Python 3.9+, Pillow, fontTools; Node.js (npx) only when new characters
need new fonts; a C compiler only for the GIF preview.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import shutil
import subprocess
import sys
import tempfile
from collections import deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sfx_synth  # noqa: E402  (same directory)

try:
    from PIL import Image, ImageDraw, ImageFilter
except ImportError:          # host tests only need the manifest/charset helpers
    Image = ImageDraw = ImageFilter = None

ROOT = Path(__file__).resolve().parent.parent
FIT_W, FIT_H = 176, 124             # keep in sync with main/weapon_layout.h
MODES = {"semi": 0, "burst": 1, "auto": 2}
GROUPS = {"pistol": 0, "assault": 1, "battle": 2, "smg": 3, "shotgun": 4}   # 与 main/weapon_types.h 的 wpn_group_t 一致
# 各分类默认弹壳（像素）：9mm 短，5.56 中，7.62×51 长；12 号霰弹壳粗、红色塑料壳身 + 铜壳头
# 英文界面的类别名：清单里可写 "category_en" 覆盖；没写就查这张表，查不到报错。
CATEGORY_EN = {
    "手枪": "Pistol", "全自动手枪": "Auto Pistol", "冲锋枪": "SMG", "卡宾枪": "Carbine",
    "步枪": "Rifle", "突击步枪": "Assault Rifle", "战斗步枪": "Battle Rifle",
    "精确射手步枪": "DMR", "狙击步枪": "Sniper Rifle", "霰弹枪": "Shotgun",
    "全自动霰弹枪": "Auto Shotgun", "机枪": "Machine Gun",
}
SHELL_LEN = [6, 8, 10, 6, 10]
SHELL_THICK = [4, 4, 4, 4, 6]
SHELL_RGB = [0xD6A848, 0xD6A848, 0xD6A848, 0xD6A848, 0xC2302A]
SHELL_HEAD = [0, 0, 0, 0, 3]
LV_FONT_CONV = "lv_font_conv@1.5.3"
FONT_SPECS = (
    # name, size, extra symbols; None = full charset
    ("app_font_cn12", 12, None),
    ("app_font_cn16", 16, None),
    ("app_font_cn24", 24, None),
    ("app_font_num48", 48, "0123456789/-"),
)


class ImportError_(Exception):
    pass


def fail(msg: str) -> None:
    raise ImportError_(msg)


# ----------------------------------------------------------------------------
# manifest
# ----------------------------------------------------------------------------

MANIFEST_ART: dict = {}


def read_manifest(path: Path) -> list[dict]:
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        fail(f"找不到配置文件 {path}")
    except json.JSONDecodeError as e:
        fail(f"{path} 不是合法 JSON：第 {e.lineno} 行 {e.msg}")
    MANIFEST_ART.clear()
    MANIFEST_ART.update(data.get("art", {}))
    if MANIFEST_ART.get("style", "photo") not in ("photo", "pixel"):
        fail("art.style 只能是 photo 或 pixel")
    weapons = data.get("weapons")
    if not isinstance(weapons, list) or not weapons:
        fail("weapons.json 里需要至少一把武器（\"weapons\": [...]）")
    if len(weapons) > 16:
        fail("最多 16 把武器（Flash 与切换体验考虑）")
    seen = set()
    for i, w in enumerate(weapons):
        where = f"weapons[{i}]"
        wid = w.get("id")
        if not isinstance(wid, str) or not re.fullmatch(r"[a-z0-9_-]{1,24}", wid):
            fail(f"{where}.id 只能用小写字母/数字/-/_，1~24 个字符")
        if wid in seen:
            fail(f"武器 id 重复：{wid}")
        seen.add(wid)
        for key in ("name", "image"):
            if not isinstance(w.get(key), str) or not w[key].strip():
                fail(f"{wid}: 缺少 {key}")
        if len(w["name"]) > 10:
            fail(f"{wid}: 名称最多 10 个字，屏幕放不下更长的")
        mag = w.get("mag")
        if not isinstance(mag, dict) or ("box" not in mag and "poly" not in mag):
            fail(f"{wid}: 必须手动框选弹匣，填写 \"mag\": {{\"box\": [x, y, 宽, 高]}}")
        cap = w.get("capacity", 30)
        rpm = w.get("rpm", 600)
        if not (isinstance(cap, int) and 1 <= cap <= 99):
            fail(f"{wid}: capacity 必须是 1~99")
        if not (isinstance(rpm, int) and 30 <= rpm <= 1200):
            fail(f"{wid}: rpm 必须是 30~1200")
        if w.get("group", "assault") not in GROUPS and "group" in w:
            fail(f"{wid}: group 只能是 pistol（手枪）/ assault（突击步枪）/ battle（战斗步枪）/ smg（冲锋枪）/ shotgun（霰弹枪）")
        modes = w.get("modes", ["semi"])
        if not modes or any(m not in MODES for m in modes):
            fail(f"{wid}: modes 只能包含 semi / burst / auto")
    return weapons


def box_of(spec: dict, key: str, wid: str) -> list[tuple[float, float]]:
    """Return a polygon for a {"box": [...]} or {"poly": [...]} spec."""
    if "poly" in spec:
        pts = spec["poly"]
        if not isinstance(pts, list) or len(pts) < 3:
            fail(f"{wid}: {key}.poly 至少 3 个点")
        return [(float(x), float(y)) for x, y in pts]
    b = spec["box"]
    if not (isinstance(b, list) and len(b) == 4 and b[2] > 0 and b[3] > 0):
        fail(f"{wid}: {key}.box 格式是 [x, y, 宽, 高]，宽高要大于 0")
    x, y, w, h = map(float, b)
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


# ----------------------------------------------------------------------------
# image processing
# ----------------------------------------------------------------------------

def color_dist(a, b) -> float:
    return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)


def segment_background(img: Image.Image, cfg: dict) -> Image.Image:
    """Cut a dark weapon (plus warm tan accessories) out of a busy photo background.

    For photos where the background is not a flat colour (wall, floor, bokeh):
    keep pixels that are dark, or warm low-saturation tan; drop greens/bright greys;
    keep the largest connected part; fill small holes (reflections, white markings)
    but keep large real openings (skeleton stocks, trigger guards).
    Requires numpy + scipy.
    """
    try:
        import numpy as np
        from scipy import ndimage
    except ImportError:
        fail("background: segment 需要 numpy 和 scipy：pip install numpy scipy")
    a = np.asarray(img.convert("RGB"), dtype=np.float32) / 255.0
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    mx, mn = a.max(axis=2), a.min(axis=2)
    lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
    sat = np.where(mx > 1e-3, (mx - mn) / np.maximum(mx, 1e-3), 0)
    hue = np.zeros_like(mx)
    d = np.maximum(mx - mn, 1e-6)
    hue = np.where(mx == r, ((g - b) / d) % 6, np.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60
    dark = lum < float(cfg.get("dark", 0.36))
    tan = (hue > float(cfg.get("tan_hue_min", 5))) & (hue < 55) & (sat > float(cfg.get("tan_sat", 0.2))) & (lum < 0.85)
    m = dark | tan
    m = ndimage.binary_opening(m, iterations=1)
    m = ndimage.binary_closing(m, iterations=2)
    lab, n = ndimage.label(m)
    if n == 0:
        fail("前景分割失败：没有找到深色的枪身，调 background_dark")
    sizes = ndimage.sum(m, lab, range(1, n + 1))
    keep = lab == (1 + int(np.argmax(sizes)))
    # 填补小空洞（反光、白色刻字）；大空洞（镂空枪托、扳机护圈）保留
    holes = ndimage.binary_fill_holes(keep) & ~keep
    hl, hn = ndimage.label(holes)
    if hn:
        hs = ndimage.sum(holes, hl, range(1, hn + 1))
        limit = keep.size * float(cfg.get("hole_fill", 0.0004))
        small = np.isin(hl, 1 + np.nonzero(hs < limit)[0])
        keep = keep | small
    alpha = Image.fromarray((keep * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.8))
    out = img.convert("RGBA")
    out.putalpha(alpha)
    return out


def apply_attachments(cut: Image.Image, w: dict, src_root: Path) -> Image.Image:
    """Composite accessories (optics, suppressors...) cut from other pictures onto the weapon.

    Each item: {"image", "crop": [x,y,w,h], "flip": bool, "bg_tolerance": n,
                "width": target width, "at": [x,y], "anchor": "left-mid" | "bottom-left" | "top-left",
                "clear": [[x,y,w,h], ...]}   # regions of the weapon to remove first (old muzzle device)
    Coordinates are in the weapon picture after crop/rotation (same as the other boxes).
    """
    out = cut.copy()
    for i, a in enumerate(w.get("attachments", [])):
        where = f"{w['id']}.attachments[{i}]"
        path = (src_root / a["image"]).resolve()
        if not path.is_file():
            fail(f"{where}: 找不到图片 {path}")
        im = Image.open(path)
        im.load()
        if a.get("crop"):
            x, y, cw, ch = a["crop"]
            im = im.crop((x, y, x + cw, y + ch))
        if a.get("background") == "segment":
            im = segment_background(im, {k[len("background_"):]: v for k, v in a.items()
                                         if k.startswith("background_")})
        else:
            im = remove_background(im, {"bg_tolerance": a.get("bg_tolerance", 30), "background": "remove"})
        bb = alpha_bbox(im)
        if bb is None:
            fail(f"{where}: 去背景后是空的")
        im = im.crop(bb)
        if a.get("flip"):
            im = im.transpose(Image.FLIP_LEFT_RIGHT)
        tw = int(a["width"])
        im = resize_rgba(im, (tw, max(1, round(im.height * tw / im.width))))
        for cx, cy, cw2, ch2 in a.get("clear", []):
            ImageDraw.Draw(out).rectangle([cx, cy, cx + cw2 - 1, cy + ch2 - 1], fill=(0, 0, 0, 0))
        ax, ay = a["at"]
        anchor = a.get("anchor", "left-mid")
        if anchor == "left-mid":
            ay = ay - im.height / 2
        elif anchor == "bottom-left":
            ay = ay - im.height
        px, py = round(ax), round(ay)
        if px < 0 or py < 0 or px + im.width > out.width or py + im.height > out.height:
            # 画布不够就扩边（配件可能伸出原图，例如加长的消音器）
            nx0, ny0 = min(0, px), min(0, py)
            nw = max(out.width, px + im.width) - nx0
            nh = max(out.height, py + im.height) - ny0
            big = Image.new("RGBA", (nw, nh), (0, 0, 0, 0))
            big.paste(out, (-nx0, -ny0))
            out = big
            if nx0 or ny0:
                fail(f"{where}: 配件超出了图片左/上边界，先用 crop 给原图留边")
        out.alpha_composite(im, (px, py))
    return out


def saturated_foreground(img: Image.Image, cfg: dict) -> Image.Image:
    """Cut a coloured object (e.g. an orange bakelite magazine) off a speckled light
    background: keep saturated or dark pixels, drop specks, keep the largest blob."""
    try:
        import numpy as np
        from scipy import ndimage
    except ImportError:
        fail("background: saturated 需要 numpy 和 scipy：pip install numpy scipy")
    rgb = np.asarray(img.convert("RGB")).astype(np.float32) / 255
    mx, mn = rgb.max(axis=2), rgb.min(axis=2)
    sat = np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-6), 0)
    mask = (sat > float(cfg.get("sat_min", 0.28))) | (mx < float(cfg.get("dark_max", 0.3)))
    mask = ndimage.binary_opening(mask, iterations=2)
    lab, n = ndimage.label(mask)
    if n == 0:
        fail("background: saturated 没找到前景，调 sat_min / dark_max")
    sizes = ndimage.sum(mask, lab, range(1, n + 1))
    mask = ndimage.binary_fill_holes(lab == (int(np.argmax(sizes)) + 1))
    mask = ndimage.binary_closing(mask, iterations=2)
    a = Image.fromarray((mask * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.8))
    out = img.convert("RGBA")
    out.putalpha(a)
    return out


def remove_background(img: Image.Image, cfg: dict) -> Image.Image:
    """Flood-fill the background from the border, then soften the edge."""
    img = img.convert("RGBA")
    w, h = img.size
    px = img.load()
    alpha_used = any(px[x, y][3] < 250 for x, y in
                     ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)))
    if alpha_used and cfg.get("background") != "remove":
        return img   # already transparent

    corners = [px[0, 0], px[w - 1, 0], px[0, h - 1], px[w - 1, h - 1]]
    bg = tuple(sorted(c[i] for c in corners)[1] for i in range(3))
    tol = float(cfg.get("bg_tolerance", 40))
    lo, hi = tol * 0.5, tol * 1.6

    removed = bytearray(w * h)
    q = deque()
    for x in range(w):
        q.append((x, 0))
        q.append((x, h - 1))
    for y in range(h):
        q.append((0, y))
        q.append((w - 1, y))
    while q:
        x, y = q.popleft()
        i = y * w + x
        if removed[i]:
            continue
        if color_dist(px[x, y], bg) > tol:
            continue
        removed[i] = 1
        if x > 0: q.append((x - 1, y))
        if x < w - 1: q.append((x + 1, y))
        if y > 0: q.append((x, y - 1))
        if y < h - 1: q.append((x, y + 1))

    # Background-coloured holes enclosed by the weapon (trigger guard, stock gap).
    if not cfg.get("keep_holes", False):
        min_area = max(30, w * h // 4000)
        seen = bytearray(w * h)
        for sy in range(h):
            for sx in range(w):
                i0 = sy * w + sx
                if removed[i0] or seen[i0] or color_dist(px[sx, sy], bg) > lo:
                    continue
                comp = []
                q.append((sx, sy))
                seen[i0] = 1
                while q:
                    x, y = q.popleft()
                    comp.append(y * w + x)
                    for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                        if 0 <= nx < w and 0 <= ny < h:
                            j = ny * w + nx
                            if not seen[j] and not removed[j] and color_dist(px[nx, ny], bg) <= tol:
                                seen[j] = 1
                                q.append((nx, ny))
                if len(comp) >= min_area:
                    for j in comp:
                        removed[j] = 1

    # Alpha + edge decontamination within 2 px of the removed area.
    out = img.copy()
    op = out.load()
    for y in range(h):
        for x in range(w):
            i = y * w + x
            if removed[i]:
                op[x, y] = (0, 0, 0, 0)
                continue
            near = False
            for dy in (-2, -1, 0, 1, 2):
                yy = y + dy
                if 0 <= yy < h:
                    row = yy * w
                    for dx in (-2, -1, 0, 1, 2):
                        xx = x + dx
                        if 0 <= xx < w and removed[row + xx]:
                            near = True
                            break
                if near:
                    break
            if not near:
                continue
            r, g, b, _ = px[x, y]
            d = color_dist((r, g, b), bg)
            if d >= hi:
                continue
            a = max(0.0, (d - lo) / (hi - lo))
            if a <= 0.02:
                op[x, y] = (0, 0, 0, 0)
                continue
            un = [min(255, max(0, round((c - bc * (1 - a)) / a))) for c, bc in zip((r, g, b), bg)]
            op[x, y] = (un[0], un[1], un[2], round(a * 255))
    return out


def alpha_bbox(img: Image.Image, threshold: int = 8):
    a = img.getchannel("A").point(lambda v: 255 if v > threshold else 0)
    return a.getbbox()


def resize_rgba(img: Image.Image, size) -> Image.Image:
    # premultiplied resize avoids dark/white fringes on transparent edges
    return img.convert("RGBa").resize(size, Image.LANCZOS).convert("RGBA")


def polygon_mask(size, poly) -> Image.Image:
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).polygon([(round(x), round(y)) for x, y in poly], fill=255)
    return m


def apply_mask(img: Image.Image, mask: Image.Image, keep: bool) -> Image.Image:
    out = img.copy()
    a = out.getchannel("A")
    if keep:
        a = Image.composite(a, Image.new("L", img.size, 0), mask)
    else:
        a = Image.composite(Image.new("L", img.size, 0), a, mask)
    out.putalpha(a)
    return out


def shade(img: Image.Image, mask: Image.Image, factor: float, tint=(0, 0, 0)) -> Image.Image:
    out = img.copy()
    px, mp = out.load(), mask.load()
    w, h = out.size
    for y in range(h):
        for x in range(w):
            if mp[x, y] > 127:
                r, g, b, a = px[x, y]
                px[x, y] = (min(255, round(r * factor + tint[0])),
                            min(255, round(g * factor + tint[1])),
                            min(255, round(b * factor + tint[2])), a)
    return out


def crop_layer(img: Image.Image):
    bb = alpha_bbox(img)
    if bb is None:
        return None, (0, 0)
    return img.crop(bb), (bb[0], bb[1])


def to_rgb565a8(img: Image.Image) -> bytes:
    img = img.convert("RGBA")
    color = bytearray()
    alpha = bytearray()
    for r, g, b, a in (img.get_flattened_data() if hasattr(img, "get_flattened_data") else img.getdata()):
        if a == 0:
            r = g = b = 0
        v = ((r * 31 + 127) // 255) << 11 | ((g * 63 + 127) // 255) << 5 | ((b * 31 + 127) // 255)
        color += bytes((v & 0xFF, v >> 8))
        alpha.append(a)
    return bytes(color + alpha)


def make_barrel(length: int, height: int) -> Image.Image:
    """Side view of a pistol barrel: round tube in front, squarer chamber hood at the rear."""
    ss = 4
    W, H = length * ss, height * ss
    hood_h = H
    tube_h = max(ss * 3, round(H * 0.72))
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    hood_w = round(W * 0.24)
    ty = (H - tube_h) // 2
    # tube with a vertical steel gradient
    for y in range(tube_h):
        f = y / max(1, tube_h - 1)
        v = 118 - 70 * f if f > 0.18 else 150 - 120 * f
        d.line([(hood_w - ss, ty + y), (W - 1, ty + y)], fill=(round(v), round(v + 3), round(v + 8), 255))
    d.rectangle([W - ss * 2, ty, W - 1, ty + tube_h - 1], fill=(24, 25, 28, 255))      # crown
    # chamber hood
    for y in range(hood_h):
        f = y / max(1, hood_h - 1)
        v = 96 - 46 * f if f > 0.12 else 140
        d.line([(0, y), (hood_w, y)], fill=(round(v), round(v + 3), round(v + 8), 255))
    d.line([(hood_w, 0), (hood_w, hood_h - 1)], fill=(30, 31, 34, 255), width=ss)
    return img.resize((length, height), Image.LANCZOS)


def muzzle_flash(frame: int) -> Image.Image:
    """Procedural muzzle flash: a hot core with flame spikes, pointing right."""
    w, h = 44, 32
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    px = img.load()
    cy = (h - 1) / 2
    spikes = [(0.0, 1.0), (0.42, 0.62), (-0.42, 0.62), (0.85, 0.38), (-0.85, 0.38)]
    if frame:
        spikes = [(0.0, 0.85), (0.3, 0.75), (-0.3, 0.75), (0.65, 0.5), (-0.65, 0.5), (1.1, 0.3), (-1.1, 0.3)]
    for y in range(h):
        for x in range(w):
            dx, dy = x / (w - 1), (y - cy) / (h / 2)
            ang = math.atan2(dy * 0.55, max(dx, 1e-3))
            reach = 0.0
            for sa, sl in spikes:
                da = abs(ang - sa * 0.9)
                reach = max(reach, sl * max(0.0, 1 - da / 0.42))
            r = math.hypot(dx, dy * 0.55)
            core = max(0.0, 1 - math.hypot(dx * 2.6, dy * 1.1))
            body = max(0.0, 1 - r / max(reach, 0.05)) if reach > 0 else 0.0
            v = max(core, body * 0.95)
            if v <= 0.02:
                continue
            heat = min(1.0, core * 1.8 + body * 0.8)
            col = (255, round(170 + 85 * heat), round(60 + 195 * heat ** 2))
            px[x, y] = (*col, round(255 * min(1.0, v * 2.0)))
    return img


def convex_hull(pts):
    pts = sorted(set((float(x), float(y)) for x, y in pts))
    if len(pts) < 3:
        return pts

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

    lower, upper = [], []
    for p in pts:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
            lower.pop()
        lower.append(p)
    for p in reversed(pts):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
            upper.pop()
        upper.append(p)
    return lower[:-1] + upper[:-1]


def row_profile(img: Image.Image, bottom_rows: int = 0):
    """(median opaque row width, (centre x, y) of the bottom 4 % rows) of an L/RGBA image.

    bottom_rows > 0 restricts the width median to that many lowest opaque rows."""
    a = (img.getchannel("A") if img.mode == "RGBA" else img).load()
    w, h = img.size
    rows = []
    for y in range(h):
        xs = [x for x in range(w) if a[x, y] > 100]
        if xs:
            rows.append((y, xs[0], xs[-1]))
    if not rows:
        fail("弹匣图层为空")
    span = rows[-bottom_rows:] if bottom_rows > 0 else rows
    widths = sorted(r[2] - r[1] + 1 for r in span)
    bottom = rows[-max(1, len(rows) // 25):]
    cx = sum((r[1] + r[2]) / 2 for r in bottom) / len(bottom)
    return widths[len(widths) // 2], (cx, rows[-1][0] + 1)


def place_mag_image(w: dict, src_root: Path, poly, canvas_size) -> Image.Image:
    """Put a separately supplied magazine picture where the framed magazine is.

    The picture is background-removed, rotated by mag.angle (degrees, positive =
    bottom swings forward/right), scaled so its width matches the framed region and
    aligned bottom-centre to it. mag.scale / mag.offset fine-tune the fit.
    """
    spec = w["mag"]
    wid = w["id"]
    path = (src_root / spec["image"]).resolve()
    if not path.is_file():
        fail(f"{wid}: 找不到弹匣图片 {path}")
    m = Image.open(path)
    m.load()
    if spec.get("background") == "saturated":      # 斑点/纹理背景上的彩色弹匣（如胶木 AK 弹匣）
        m = saturated_foreground(m, {k[len("background_"):]: v for k, v in spec.items()
                                     if k.startswith("background_")})
    else:
        m = remove_background(m, {"bg_tolerance": spec.get("bg_tolerance", w.get("bg_tolerance", 40))})
    bb = alpha_bbox(m)
    if bb is None:
        fail(f"{wid}: 弹匣图片去背景后是空的")
    m = m.crop(bb)
    sat = float(spec.get("saturation", 1.0))
    if sat != 1.0:
        from PIL import ImageEnhance
        alpha = m.getchannel("A")
        m = ImageEnhance.Color(m.convert("RGB")).enhance(sat).convert("RGBA")
        m.putalpha(alpha)
    br = float(spec.get("brightness", 1.0))
    if br != 1.0:
        m = shade(m, Image.new("L", m.size, 255), br)
    if spec.get("flip_image"):
        m = m.transpose(Image.FLIP_LEFT_RIGHT)
    ang = float(spec.get("angle", 0))
    if ang:
        m = m.rotate(ang, resample=Image.BICUBIC, expand=True)
        m = m.crop(alpha_bbox(m))
    # 配准：按“每行横向宽度的中位数”缩放（斜放的长弹匣也成立），再把两边最底部几行的
    # 中心对齐——原图露出的那截弹匣与单独弹匣图的底板重合，上半截藏进枪身后面。
    target = polygon_mask(canvas_size, poly)
    tw, (tbx, tby) = row_profile(target)
    t_rows = sum(1 for _ in filter(None, (target.getbbox(),))) and (target.getbbox()[3] - target.getbbox()[1])
    mw, (mbx, mby) = row_profile(m)
    k = tw / mw
    for _ in range(3):
        # 只比较单独弹匣图底部与“原图露出部分”等高的那一段（弹匣上下粗细可能不同）
        mw, _c = row_profile(m, max(1, round(t_rows / k)))
        k = tw / mw
    k *= float(spec.get("scale", 1.0))
    m = resize_rgba(m, (max(1, round(m.width * k)), max(1, round(m.height * k))))
    ox, oy = spec.get("offset", [0, 0])
    x = round(tbx - mbx * k)
    y = round(tby - mby * k)
    if spec.get("align", "well") == "well":
        # 横向按“弹匣井口”对齐：在原图弹匣露出区域的最上面几行（井口处）比较中心 x，
        # 让弹匣正对井口插进去；纵向仍与底部对齐。缩放、倾角不同也不会插偏。
        ta = target.load()
        tb = target.getbbox()
        band = range(tb[1], min(tb[3], tb[1] + max(2, (tb[3] - tb[1]) // 10)))
        tcs = []
        for yy in band:
            xs_ = [xx for xx in range(tb[0], tb[2]) if ta[xx, yy] > 127]
            if xs_:
                tcs.append((xs_[0] + xs_[-1]) / 2)
        ma = m.getchannel("A").load()
        mcs = []
        for yy in band:
            my_ = yy - y
            if 0 <= my_ < m.height:
                xs_ = [xx for xx in range(m.width) if ma[xx, my_] > 100]
                if xs_:
                    mcs.append(x + (xs_[0] + xs_[-1]) / 2)
        if tcs and mcs:
            x += round(sum(tcs) / len(tcs) - sum(mcs) / len(mcs))
    # 手动偏移最后叠加（原图像素），不会被自动对齐抵消
    x += round(ox)
    y += round(oy)
    layer = Image.new("RGBA", canvas_size, (0, 0, 0, 0))
    layer.alpha_composite(m, (max(0, x), max(0, y)), (max(0, -x), max(0, -y)))
    # 弹匣井：原图露出的那截弹匣沿弹匣轴线（drop_angle）向枪内延伸的通道。
    # 单独弹匣图超出通道的部分（比原弹匣宽、角度略有偏差）一律裁掉，否则会从握把后侧、
    # 扳机护圈空洞等处“穿模”露出来；裁完后滑出/插入时弹匣宽度也与原图一致。
    if spec.get("clip_to_well", False):
        t = math.tan(math.radians(float(spec.get("drop_angle", 0))))
        reach = canvas_size[1] * 2
        shifted = [(px + t * reach, py - reach) for px, py in poly]
        well = polygon_mask(canvas_size, convex_hull(list(poly) + shifted))
        layer.putalpha(Image.composite(layer.getchannel("A"), Image.new("L", canvas_size, 0), well))
    if "top" in spec:
        # 弹匣顶端本该藏在枪里：高于这条线的部分裁掉，免得从套筒/机匣上方露出来
        ImageDraw.Draw(layer).rectangle([0, 0, canvas_size[0], int(spec["top"]) - 1], fill=(0, 0, 0, 0))
    return layer


# ----------------------------------------------------------------------------
# pixel-art redraw
# ----------------------------------------------------------------------------
# 共享调色板：所有武器用同一套色阶，光照统一为“上方主光 + 冷色轮廓光”，
# 与界面深蓝灰背景（#10141B → #1B2331）协调。色阶从暗到亮。
RAMPS = {
    "steel": ["#141821", "#1D222D", "#272E3B", "#333C4C", "#434E61", "#58657A", "#74829A", "#98A6BC", "#C3CEDD"],
    "brown": ["#21150F", "#2F1E15", "#40291C", "#553624", "#6C462F", "#875A3C", "#A4724D", "#C08D62"],
    "olive": ["#1F2016", "#2C2E1F", "#3B3E2A", "#4E5237", "#636847", "#7C815A", "#989C72"],
    "brass": ["#4A3414", "#6E4E1F", "#946A2A", "#B98738", "#D6A848", "#EBC56B", "#F6DE98"],
    "tan": ["#251E16", "#352B20", "#483B2C", "#5E4E3B", "#77644C", "#927C60", "#AD9676", "#C6AF8E", "#DDCAA9"],
    "orange": ["#5A1E10", "#83301A", "#B04424", "#D85C30", "#F07D45", "#F8A26A"],
}
OUTLINE = (7, 9, 13, 255)


def _hex(c: str):
    return tuple(int(c[i:i + 2], 16) for i in (1, 3, 5))


RAMPS_RGB = {k: [_hex(c) for c in v] for k, v in RAMPS.items()}


def _lum(r, g, b):
    return (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0


def _ramp_for(r, g, b, warm=None):
    import colorsys
    h, s_, v = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
    hue = h * 360
    if warm and v >= 0.1 and s_ >= 0.07 and (hue < 60 or hue > 340):
        # 暖色为主的枪（沙色/棕色）：低饱和的阴影仍归到主色阶，避免出现蓝灰色斑
        if s_ < 0.2:
            return warm
    if 0.12 <= s_ < 0.2 and 15 < hue < 50 and v > 0.35:
        return "tan"                         # 低饱和但明确的沙色配件（放大镜、激光盒等）
    if s_ < 0.2 or v < 0.1:
        return "steel"
    if (hue < 25 or hue > 340) and s_ > 0.6 and v > 0.55:
        return "orange"                      # 只有明亮的纯橙（托弹板、标识）；深红棕归棕色
    if hue < 48:
        if 36 < hue and v > 0.65 and s_ > 0.55:
            return "brass"                   # 只有偏金黄、又亮又饱和的（弹壳、黄铜件）
        return "tan" if (s_ < 0.45 and v > 0.3) else "brown"   # 沙色/狼棕（低饱和暖色）
    if hue < 95:
        return "olive"
    return "steel"


def art_dominant(img: Image.Image, pixel: int):
    """Dominant warm ramp of a weapon (\"tan\"/\"brown\"), or None when it is mostly steel/black."""
    small = img.convert("RGBa").resize((max(1, img.width // (pixel * 2)), max(1, img.height // (pixel * 2))),
                                       Image.BOX).convert("RGBA")
    counts = {}
    for r, g, b, a in small.getdata():
        if a < 128:
            continue
        k = _ramp_for(r, g, b)
        counts[k] = counts.get(k, 0) + 1
    total = sum(counts.values()) or 1
    warm = max(("tan", "brown"), key=lambda k: counts.get(k, 0))
    return warm if counts.get(warm, 0) / total > 0.35 else None


def art_norm(img: Image.Image, pixel: int):
    """Luminance stretch (low, high) measured on the whole weapon at art resolution."""
    small = img.convert("RGBa").resize((max(1, img.width // pixel), max(1, img.height // pixel)),
                                       Image.BOX).convert("RGBA")
    ls = sorted(_lum(r, g, b) for r, g, b, a in small.getdata() if a >= 128)
    if not ls:
        return (0.0, 1.0)
    lo, hi = ls[int(len(ls) * 0.03)], ls[int(len(ls) * 0.97) - 1]
    return (lo, max(hi, lo + 0.08))


def pixelize(layer: Image.Image, pixel: int, norm, outline: bool = True, opts: dict | None = None) -> Image.Image:
    """Redraw one layer as pixel art on a `pixel`-sized grid anchored at the canvas origin."""
    opts = opts or {}
    smooth = float(opts.get("smooth", 0.5))       # 亮度平滑半径（像素块），越大越干净、细节越少
    step = int(opts.get("step", 1))               # 内部色阶间隔：1 = 每档都用（细节多），2 = 隔档（更平）
    detail = float(opts.get("detail", 10))        # 结构线阈值（亮度差），越小保留的缝隙/棱边越多
    W, H = layer.size
    aw, ah = W // pixel, H // pixel
    small = layer.crop((0, 0, aw * pixel, ah * pixel)).convert("RGBa").resize((aw, ah), Image.BOX).convert("RGBA")
    rgb = small.convert("RGB")
    if smooth >= 1.0:
        rgb = rgb.filter(ImageFilter.MedianFilter(3))
    # 亮度先平滑（去照片纹理/反光斑），量化后再用众数滤波去孤立杂点
    lum_img = Image.new("L", (aw, ah))
    lum_img.putdata([round(_lum(*c) * 255) for c in rgb.getdata()])
    raw_lum = lum_img.copy()
    if smooth > 0:
        lum_img = lum_img.filter(ImageFilter.GaussianBlur(smooth))
    sa, sc, sl, sr = small.getchannel("A").load(), rgb.load(), lum_img.load(), raw_lum.load()
    lo, hi = norm
    solid = [[sa[x, y] >= 110 for x in range(aw)] for y in range(ah)]
    names = list(RAMPS_RGB)
    code = Image.new("L", (aw, ah), 0)          # ramp*32 + level，0 = 透明
    cp = code.load()
    for y in range(ah):
        for x in range(aw):
            if not solid[y][x]:
                continue
            r, g, b = sc[x, y]
            ramp = _ramp_for(r, g, b, opts.get("_warm"))
            sh = opts.get("steel_hues")                        # 例如 AK 机匣的黄绿锈色 → 钢色，木托不受影响
            if sh and ramp != "steel":
                import colorsys
                hh, ss, _ = colorsys.rgb_to_hsv(r / 255, g / 255, b / 255)
                if sh[0] <= hh * 360 <= sh[1] and ss < float(opts.get("steel_sat_max", 0.5)):
                    ramp = "steel"
            ramp = (opts.get("remap") or {}).get(ramp, ramp)   # 例如木托高光 orange → brown
            n = len(RAMPS_RGB[ramp])
            t = (sl[x, y] / 255 - lo) / (hi - lo)
            t = min(1.0, max(0.0, t))
            # 内部只用隔档色阶：暗 / 基 / 亮 三档左右，细节靠轮廓光和描边表现
            lv = 1 + step * round(t * (n - 3) / step)
            d = sr[x, y] - sl[x, y]
            if d < -detail:
                lv -= 2                      # 缝隙、孔洞、凹槽：暗一档的结构线
            elif d > detail * 1.3:
                lv += 1                      # 棱边、凸起：亮一档
            cp[x, y] = 1 + names.index(ramp) * 32 + max(0, min(n - 1, lv))
    # 众数滤波只清理孤立的单点杂色，保留 1 像素宽的结构线
    filt = code.filter(ImageFilter.ModeFilter(3)).load()
    raw = code.load()
    for y in range(ah):
        for x in range(aw):
            v = raw[x, y]
            if not v:
                continue
            same = sum(1 for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))
                       if 0 <= x + dx < aw and 0 <= y + dy < ah and raw[x + dx, y + dy] == v)
            if same == 0:
                raw[x, y] = filt[x, y] or v
    cp = raw
    levels = {}
    for y in range(ah):
        for x in range(aw):
            if not solid[y][x]:
                continue
            v = cp[x, y] or 1                       # 众数滤波可能把边缘点变成透明值
            ramp = names[(v - 1) // 32]
            lv = (v - 1) % 32
            n = len(RAMPS_RGB[ramp])
            up = y == 0 or not solid[y - 1][x]
            down = y == ah - 1 or not solid[y + 1][x]
            if up:
                lv += 2                      # 上方主光照到的边缘：轮廓高光
            elif down:
                lv -= 1                      # 背光的下缘
            levels[(x, y)] = (ramp, max(0, min(n - 1, lv)))
    out = Image.new("RGBA", (aw, ah), (0, 0, 0, 0))
    op = out.load()
    for (x, y), (ramp, lv) in levels.items():
        op[x, y] = (*RAMPS_RGB[ramp][lv], 255)
    if outline:
        for y in range(ah):
            for x in range(aw):
                if solid[y][x]:
                    continue
                if any(0 <= x + dx < aw and 0 <= y + dy < ah and solid[y + dy][x + dx]
                       for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))):
                    op[x, y] = OUTLINE
    big = out.resize((aw * pixel, ah * pixel), Image.NEAREST)
    canvas = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    canvas.paste(big, (0, 0))
    return canvas


def pixel_flash(img: Image.Image, pixel: int) -> Image.Image:
    """Muzzle flash as 4-colour pixel art."""
    pal = [(255, 246, 216), (255, 212, 90), (255, 138, 42), (214, 74, 24)]
    aw, ah = img.width // pixel, img.height // pixel
    small = img.convert("RGBa").resize((aw, ah), Image.BOX).convert("RGBA")
    out = Image.new("RGBA", (aw, ah), (0, 0, 0, 0))
    sp, op = small.load(), out.load()
    for y in range(ah):
        for x in range(aw):
            r, g, b, a = sp[x, y]
            if a < 90:
                continue
            heat = (g + b) / 510
            idx = 0 if heat > 0.82 else 1 if heat > 0.6 else 2 if heat > 0.42 else 3
            op[x, y] = (*pal[idx], 255)
    return out.resize((aw * pixel, ah * pixel), Image.NEAREST)


# ----------------------------------------------------------------------------
# per-weapon build
# ----------------------------------------------------------------------------

def category_en(w: dict) -> str:
    if w.get("category_en"):
        return str(w["category_en"]).strip()
    cat = str(w.get("category", "")).strip()
    if cat in CATEGORY_EN:
        return CATEGORY_EN[cat]
    fail(f"{w.get('id')}: 类别“{cat}”没有英文名，请在清单里加 \"category_en\"")


def infer_group(category: str) -> int:
    if "霰弹" in category:
        return GROUPS["shotgun"]
    if "冲锋" in category:
        return GROUPS["smg"]
    if "手枪" in category:
        return GROUPS["pistol"]
    if "战斗" in category:
        return GROUPS["battle"]
    return GROUPS["assault"]


def build_weapon(w: dict, src_root: Path, art: dict | None = None) -> dict:
    wid = w["id"]
    path = (src_root / w["image"]).resolve()
    if not path.is_file():
        fail(f"{wid}: 找不到图片 {path}")
    raw = Image.open(path)
    raw.load()
    if w.get("crop"):
        # 图里有多个视图时先裁出要用的那一张；之后坐标以裁剪后的图为准
        x, y, cw, ch = w["crop"]
        raw = raw.crop((x, y, x + cw, y + ch))
    for ex0, ey0, ew, eh in w.get("erase", []):
        # 涂掉水印/杂物：用左上角背景色填充（坐标以裁剪后的图为准）
        raw = raw.convert("RGBA") if raw.mode not in ("RGB", "RGBA") else raw.copy()
        ImageDraw.Draw(raw).rectangle([ex0, ey0, ex0 + ew - 1, ey0 + eh - 1], fill=raw.getpixel((0, 0)))
    if w.get("desaturate"):
        # 去掉锈迹/包浆：除 keep 多边形（木托、握把、护木等）以外的部分全部去色成灰，
        # 像素化后就只剩钢色（坐标以裁剪后的图为准）
        rgb = raw.convert("RGBA")
        keep = Image.new("L", rgb.size, 0)
        kd = ImageDraw.Draw(keep)
        for poly in w["desaturate"].get("keep", []):
            kd.polygon([tuple(p) for p in poly], fill=255)
        grey = rgb.convert("LA").convert("RGBA")
        grey.putalpha(rgb.getchannel("A"))
        raw = Image.composite(rgb, grey, keep)
    rot = float(w.get("rotate", 0))
    pre_rot_size = raw.size
    if rot and w.get("coords") == "original":
        # 坐标按原图填写：随图片一起旋转（PIL 逆时针旋转 -rot 度，expand）
        th = math.radians(-rot)
        W1, H1 = pre_rot_size
        cs, sn = math.cos(th), math.sin(th)
        W2 = abs(W1 * cs) + abs(H1 * sn)
        H2 = abs(W1 * sn) + abs(H1 * cs)

        def _rp(pt):
            dx, dy = pt[0] - W1 / 2, pt[1] - H1 / 2
            return [W2 / 2 + dx * cs + dy * sn, H2 / 2 - dx * sn + dy * cs]

        def _poly_of(spec):
            return [_rp(p) for p in box_of(spec, "?", wid)]

        w = json.loads(json.dumps(w))
        for key in ("mag", "slide", "port"):
            if w.get(key):
                w[key]["poly"] = _poly_of(w[key])
                w[key].pop("box", None)
        for key in ("muzzle", "eject"):
            if key in w:
                w[key] = _rp(w[key])
        if "pivot" in w.get("mag", {}):
            w["mag"]["pivot"] = _rp(w["mag"]["pivot"])
        if "top" in w.get("mag", {}):
            w["mag"].pop("top")
    if rot:
        # 先转正：旋转后的坐标就是清单里填写的坐标（layers.png 左图即转正后的图）
        rgba = raw.convert("RGBA")
        fill = rgba.getpixel((0, 0))
        raw = rgba.rotate(-rot, resample=Image.BICUBIC, expand=True, fillcolor=fill)
    if w.get("background") == "segment":
        cut = segment_background(raw, {k[len("background_"):]: v for k, v in w.items()
                                       if k.startswith("background_")})
    else:
        cut = remove_background(raw, w)
    if w.get("attachments"):
        cut = apply_attachments(cut, w, src_root)
    W0, H0 = cut.size

    flip = bool(w.get("flip", False))

    def fx(x):  # original -> flipped coordinates
        return (W0 - x) if flip else x

    def poly_t(poly):
        return [(fx(x), y) for x, y in poly]

    mag_poly_src = box_of(w["mag"], "mag", wid)
    mag_full = None
    if w["mag"].get("image"):
        mag_full = place_mag_image(w, src_root, mag_poly_src, cut.size)
    if flip:
        cut = cut.transpose(Image.FLIP_LEFT_RIGHT)
        if mag_full is not None:
            mag_full = mag_full.transpose(Image.FLIP_LEFT_RIGHT)

    mag_poly = poly_t(mag_poly_src)
    slide_poly = poly_t(box_of(w["slide"], "slide", wid)) if w.get("slide") else None

    bb = alpha_bbox(cut)
    if bb is None:
        fail(f"{wid}: 去背景后图片是空的，调低 bg_tolerance 或换成透明 PNG")
    # crop to the weapon (plus the hand-framed boxes, in case they stick out)
    if mag_full is not None:
        mb = alpha_bbox(mag_full)
        bb = (min(bb[0], mb[0]), min(bb[1], mb[1]), max(bb[2], mb[2]), max(bb[3], mb[3]))
    xs = [bb[0], bb[2]] + [p[0] for p in mag_poly] + ([p[0] for p in slide_poly] if slide_poly else [])
    ys = [bb[1], bb[3]] + [p[1] for p in mag_poly] + ([p[1] for p in slide_poly] if slide_poly else [])
    cx0, cy0 = max(0, math.floor(min(xs))), max(0, math.floor(min(ys)))
    cx1, cy1 = min(W0, math.ceil(max(xs))), min(H0, math.ceil(max(ys)))
    img = cut.crop((cx0, cy0, cx1, cy1))
    scale = min(FIT_W / img.width, FIT_H / img.height)
    size = (max(1, round(img.width * scale)), max(1, round(img.height * scale)))
    img = resize_rgba(img, size)

    def tp(p):  # flipped original -> body pixels
        return ((p[0] - cx0) * scale, (p[1] - cy0) * scale)

    mag_mask = polygon_mask(size, [tp(p) for p in mag_poly])
    grow = float(w["mag"].get("grow", 0))
    if grow > 0:
        # 把弹匣框向外扩：吃掉原图弹匣的描边/抗锯齿残边，掉弹匣时枪身上不留细线
        k = max(1, round(grow * scale)) * 2 + 1
        mag_mask = mag_mask.filter(ImageFilter.MaxFilter(k))
    if mag_mask.getbbox() is None:
        fail(f"{wid}: 弹匣框不在图片范围内，检查 mag.box 坐标")
    in_grip = bool(w["mag"].get("inside_grip", False))

    if mag_full is not None:
        # 单独提供的弹匣图：完整弹匣画在枪身后面，上半截被机匣挡住
        mag = resize_rgba(mag_full.crop((cx0, cy0, cx1, cy1)), size)
        # 静止时弹匣只能出现在整把枪的轮廓里（原图弹匣露出部分也在轮廓内），
        # 防止从握把前沿、扳机护圈空隙等处露出来
        # 不裁剪弹匣外形：井口以上由固件按“弹匣井口线”遮挡（见 mag_well_y）
        in_grip = False
    else:
        mag = apply_mask(img, mag_mask, keep=True)
    if in_grip:
        mag = shade(mag, mag_mask, 0.78, (10, 12, 16))   # read as a separate steel part
    body = img if in_grip else apply_mask(img, mag_mask, keep=False)

    slide = None
    if slide_poly:
        slide_mask = polygon_mask(size, [tp(p) for p in slide_poly])
        slide = apply_mask(img, slide_mask, keep=True)
        slide = apply_mask(slide, mag_mask, keep=False)
        body = apply_mask(body, slide_mask, keep=False)   # 套筒底下露出的是枪管图层和背景

    # 枪管画在与其它图层相同的画布上（便于统一像素网格）
    barrel_full = None
    if slide is not None and w["slide"].get("barrel", True) and alpha_bbox(slide) is not None:
        sbb = alpha_bbox(slide)
        sw_, sh_ = sbb[2] - sbb[0], sbb[3] - sbb[1]
        bl, bh = max(8, round(sw_ * 0.86)), max(4, round(sh_ * 0.42))
        cy = sbb[1] + sh_ * float(w["slide"].get("barrel_y", 0.46))
        barrel_full = Image.new("RGBA", size, (0, 0, 0, 0))
        barrel_full.alpha_composite(make_barrel(bl, bh), (max(0, sbb[2] - 1 - bl), max(0, round(cy - bh / 2))))

    art = dict(art or {})
    art.update(w.get("art", {}))
    pixel_style = art.get("style", "photo") == "pixel"
    pixel = max(1, int(art.get("pixel", 2))) if pixel_style else 1
    if pixel_style:
        # 像素重绘：先四周留边（描边要空间），画布尺寸取像素块的整数倍，所有图层共用一个网格
        M = pixel * 2
        PW = -(-(size[0] + 2 * M) // pixel) * pixel
        PH = -(-(size[1] + 2 * M) // pixel) * pixel

        def pad(im):
            if im is None:
                return None
            c = Image.new(im.mode, (PW, PH), 0 if im.mode == "L" else (0, 0, 0, 0))
            c.paste(im, (M, M))
            return c

        img, body, mag, slide, barrel_full, mag_mask = map(pad, (img, body, mag, slide, barrel_full, mag_mask))
        size = (PW, PH)
        _tp_photo = tp

        def tp(p):  # noqa: F811  像素画布多了 M 的边距
            x, y = _tp_photo(p)
            return (x + M, y + M)

        norm = art_norm(img, pixel)
        art = dict(art)
        # warm: false —— 钢制机匣带暖色锈斑的枪（AK）不要把低饱和像素拉到木色色阶
        art["_warm"] = None if art.get("warm") is False else (art.get("base") or art_dominant(img, pixel))
        img = pixelize(img, pixel, norm, opts=art)
        body = pixelize(body, pixel, norm, opts=art)
        mag = pixelize(mag, pixel, norm, opts=art)
        if slide is not None:
            slide = pixelize(slide, pixel, norm, opts=art)
        if barrel_full is not None:
            barrel_full = pixelize(barrel_full, pixel, norm, opts=art)

    if alpha_bbox(body) is None:
        fail(f"{wid}: 弹匣框把整把枪都框进去了")
    # 枪身图层按“整把枪静止时”的外框裁剪：拆出套筒/弹匣后坐标原点不变
    whole = alpha_bbox(img)
    body_c, body_off = body.crop(whole), (whole[0], whole[1])
    mag_c, mag_off = crop_layer(mag)
    if mag_c is None:
        fail(f"{wid}: 弹匣框里没有不透明像素，检查 mag.box")
    slide_c, slide_off = crop_layer(slide) if slide is not None else (None, (0, 0))
    barrel, barrel_off = crop_layer(barrel_full) if barrel_full is not None else (None, (0, 0))

    def rel(off):
        return (off[0] - body_off[0], off[1] - body_off[1])

    # ---- automatic anchor points (in body-layer coordinates) ----
    full_a = img.getchannel("A").load()
    sw, sh = size
    if "muzzle" in w:
        mx, my = tp((fx(w["muzzle"][0]), w["muzzle"][1]))
    else:
        cols = [x for x in range(sw) if any(full_a[x, y] > 100 for y in range(sh))]
        right = cols[-1]
        rows = [y for x in range(max(0, right - 4), right + 1) for y in range(sh) if full_a[x, y] > 100]
        mx, my = right + 1, sum(rows) / len(rows)
    port = None
    if w.get("port"):
        pp = [tp((fx(x), y)) for x, y in box_of(w["port"], "port", wid)]
        px0, py0 = min(p[0] for p in pp), min(p[1] for p in pp)
        px1, py1 = max(p[0] for p in pp), max(p[1] for p in pp)
        port = (round(px0), round(py0), max(2, round(px1 - px0)), max(2, round(py1 - py0)))
        if pixel_style:
            sn = lambda v: max(pixel, round(v / pixel) * pixel)  # noqa: E731
            port = (round(port[0] / pixel) * pixel, round(port[1] / pixel) * pixel, sn(port[2]), sn(port[3]))
    if "eject" in w:
        ex, ey = tp((fx(w["eject"][0]), w["eject"][1]))
    elif port is not None:
        ex, ey = port[0] + port[2] / 2, port[1] + port[3] / 2
    else:
        if slide_c is not None:
            ex = slide_off[0] + slide_c.width * 0.55
            ey = slide_off[1] + 2
        else:
            mb = mag_mask.getbbox()
            ex = (mb[0] + mb[2]) / 2 + (mb[2] - mb[0]) * 0.25   # 抛壳口通常在弹匣井正上方
            top = [y for y in range(sh) if full_a[min(sw - 1, int(ex)), y] > 100]
            ey = (top[0] if top else sh / 3) + 3

    # 弹匣井口线（枪身坐标 y）：弹匣在这条线以上视为“在枪里”，固件不画；以下完整显示
    well_top = min(tp(p)[1] for p in mag_poly) + float(w["mag"].get("well_offset", 0)) * scale
    well_y = round(well_top - body_off[1])
    rock = w["mag"].get("style", "straight") == "rock"
    pivot = (0, 0)
    if rock:
        if "pivot" in w["mag"]:
            gx, gy = tp((fx(w["mag"]["pivot"][0]), w["mag"]["pivot"][1]))
            pivot = (round(gx - mag_off[0]), round(gy - mag_off[1]))
        else:
            # 默认支点：弹匣顶部最靠枪口一侧的不透明像素（前挂钩）
            ma = mag_c.getchannel("A").load()
            top = next(y for y in range(mag_c.height) if any(ma[x, y] > 100 for x in range(mag_c.width)))
            band = range(top, min(mag_c.height, top + 3))
            right = max(x for y in band for x in range(mag_c.width) if ma[x, y] > 100)
            pivot = (right, top)
    elif w["mag"].get("style", "straight") != "straight":
        fail(f"{wid}: mag.style 只能是 straight 或 rock")

    rc = w.get("recoil", {})
    default_back, default_up = (10, 9) if slide_c is not None else (7, 4)
    back = int(rc.get("back", default_back))
    up = int(rc.get("up", default_up))
    travel = 0
    if slide_c is not None:
        travel = int(w["slide"].get("travel", max(6, round(slide_c.width * 0.2))))
    if port is not None and slide_c is None:
        travel = int(w["port"].get("travel", max(3, round(port[2] * 0.6))))
    if not (0 <= back <= 30 and 0 <= up <= 30 and 0 <= travel <= 60):
        fail(f"{wid}: recoil.back/up 需在 0~30，slide.travel 需在 0~60")

    modes = [MODES[m] for m in w.get("modes", ["semi"])]
    default_mode = MODES.get(w.get("default_mode", w.get("modes", ["semi"])[0]), modes[0])

    group = GROUPS[w["group"]] if "group" in w else infer_group(str(w.get("category", "")))
    return {
        "id": wid,
        "name": w["name"].strip(),
        "category": str(w.get("category", "武器")).strip(),
        "category_en": category_en(w),
        "group": group,
        "capacity": int(w.get("capacity", 30)),
        "rpm": int(w.get("rpm", 600)),
        "modes": sum(1 << m for m in modes),
        "default_mode": default_mode,
        "body": body_c, "mag": mag_c, "mag_pos": rel(mag_off),
        "port": (port[0] - body_off[0], port[1] - body_off[1], port[2], port[3]) if port else (0, 0, 0, 0),
        "barrel": barrel, "barrel_pos": rel(barrel_off) if barrel is not None else (0, 0),
        "slide": slide_c, "slide_pos": rel(slide_off) if slide_c is not None else (0, 0),
        "muzzle": (round(mx - body_off[0]), round(my - body_off[1])),
        "eject": (round(ex - body_off[0]), round(ey - body_off[1])),
        "back": back, "up": up, "travel": travel,
        "in_grip": in_grip,
        "rock": rock, "pivot": pivot, "pixel": pixel, "well_y": well_y,
        "shell_w": int(w.get("shell", {}).get("len", SHELL_LEN[group])),
        "shell_h": int(w.get("shell", {}).get("thick", SHELL_THICK[group])),
        "shell_head": int(w.get("shell", {}).get("head", SHELL_HEAD[group])),
        "shell_rgb": int(str(w.get("shell", {}).get("color", f"#{SHELL_RGB[group]:06x}")).lstrip("#"), 16),
        "sounds": sfx_synth.weapon_sounds(w, group, int(hashlib.md5(wid.encode()).hexdigest()[:6], 16)),
        "slope": round(math.tan(math.radians(float(w["mag"].get("drop_angle", 0)))) * 1000),
        # for the preview image
        "_src": cut, "_crop": (cx0, cy0), "_scale": scale,
        "_mag_poly": mag_poly, "_slide_poly": slide_poly, "_body_off": body_off,
    }


# ----------------------------------------------------------------------------
# C output
# ----------------------------------------------------------------------------

def c_bytes(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 24):
        lines.append("    " + ",".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",")
    lines.append("};\n")
    return "\n".join(lines)


def c_str(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def write_weapon_data(weapons: list[dict], out: Path, art: dict | None = None) -> int:
    parts = [
        "// 由 tools/weapon_import.py 根据 assets/weapons/weapons.json 生成，请勿手改。",
        '#include "weapon_types.h"\n',
    ]
    total = 0
    sounds: dict[bytes, str] = {}          # 内容相同的音效只存一份

    def sound(name, pcm: bytes):
        nonlocal total
        if pcm not in sounds:
            sym = f"snd_{len(sounds)}_{name}"
            sounds[pcm] = sym
            total += len(pcm)
            n = len(pcm) // 2
            vals = [int.from_bytes(pcm[i:i + 2], "little", signed=True) for i in range(0, len(pcm), 2)]
            lines = [f"static const int16_t {sym}[{n}] = {{"]
            for i in range(0, n, 16):
                lines.append("    " + ",".join(str(v) for v in vals[i:i + 16]) + ",")
            lines.append("};\n")
            parts.append("\n".join(lines))
        sym = sounds[pcm]
        return f"{{{len(pcm) // 2}, {sym}}}"

    def bitmap(name, img):
        nonlocal total
        if img is None:
            return "{0, 0, NULL}"
        data = to_rgb565a8(img)
        total += len(data)
        parts.append(c_bytes(name, data))
        return f"{{{img.width}, {img.height}, {name}}}"

    pix = (art or {}).get("style") == "pixel"
    fp = max(1, int((art or {}).get("pixel", 2)))
    flash = [bitmap(f"flash_{i}", pixel_flash(muzzle_flash(i), fp) if pix else muzzle_flash(i))
             for i in range(2)]
    rows = []
    for w in weapons:
        p = re.sub(r"[^a-z0-9]", "_", w["id"])
        body = bitmap(f"{p}_body", w["body"])
        mag = bitmap(f"{p}_mag", w["mag"])
        slide = bitmap(f"{p}_slide", w["slide"])
        barrel = bitmap(f"{p}_barrel", w["barrel"])
        snd = {k: sound(f"{p}_{k}", v) for k, v in w["sounds"].items()}
        rows.append(
            "    {\n"
            f"        .id = {c_str(w['id'])}, .name = {c_str(w['name'])}, .category = {c_str(w['category'])}, .category_en = {c_str(w['category_en'])}, .group = {w['group']},\n"
            f"        .capacity = {w['capacity']}, .rpm = {w['rpm']}, .modes = {w['modes']}, .default_mode = {w['default_mode']},\n"
            f"        .body = {body},\n"
            f"        .mag = {mag}, .mag_pos = {{{w['mag_pos'][0]}, {w['mag_pos'][1]}}},\n"
            f"        .slide = {slide}, .slide_pos = {{{w['slide_pos'][0]}, {w['slide_pos'][1]}}},\n"
            f"        .barrel = {barrel}, .barrel_pos = {{{w['barrel_pos'][0]}, {w['barrel_pos'][1]}}},\n"
            f"        .port = {{{w['port'][0]}, {w['port'][1]}, {w['port'][2]}, {w['port'][3]}}},\n"
            f"        .muzzle = {{{w['muzzle'][0]}, {w['muzzle'][1]}}}, .eject = {{{w['eject'][0]}, {w['eject'][1]}}},\n"
            f"        .recoil_back = {w['back']}, .recoil_up = {w['up']}, .slide_travel = {w['travel']}, .mag_in_grip = {int(w['in_grip'])},\n"
            f"        .mag_rock = {int(w['rock'])}, .mag_pivot = {{{w['pivot'][0]}, {w['pivot'][1]}}}, .mag_slope = {w['slope']}, .pixel = {w['pixel']}, .mag_well_y = {w['well_y']},\n"
            f"        .shell_w = {w['shell_w']}, .shell_h = {w['shell_h']}, .shell_head = {w['shell_head']}, .shell_rgb = 0x{w['shell_rgb']:06X},\n"
            f"        .snd_shot = {snd['shot']}, .snd_mag_out = {snd['mag_out']},\n"
            f"        .snd_mag_in = {snd['mag_in']}, .snd_rack = {snd['rack']},\n"
            "    },"
        )
    parts.append("const wpn_bitmap_t WPN_FLASH[2] = {" + ", ".join(flash) + "};\n")
    parts.append(f"const wpn_sound_t WPN_SND_DRY = {sound('dry', sfx_synth.dry_click())};\n")
    parts.append("const wpn_def_t WPN_DEFS[] = {\n" + "\n".join(rows) + "\n};\n")
    parts.append("const size_t WPN_COUNT = sizeof(WPN_DEFS) / sizeof(WPN_DEFS[0]);\n")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(parts), encoding="utf-8")
    return total


# ----------------------------------------------------------------------------
# fonts
# ----------------------------------------------------------------------------

STRING_RE = re.compile(r'"((?:[^"\\\n]|\\.)*)"')


def ui_strings(main_dir: Path) -> str:
    """Characters used in string literals of the app's UI sources (comments ignored)."""
    text = ""
    for src in sorted(main_dir.glob("app_*.c")) + [main_dir / "weapon_model.c", main_dir / "weapon_groups.h"]:
        code = src.read_text(encoding="utf-8")
        code = re.sub(r"/\*.*?\*/", "", code, flags=re.S)
        code = re.sub(r"//[^\n]*", "", code)
        text += "".join(STRING_RE.findall(code))
    return text


def build_charset(weapons: list[dict], main_dir: Path) -> str:
    chars = set(chr(c) for c in range(0x20, 0x7F))
    chars |= set(ui_strings(main_dir))
    for w in weapons:
        chars |= set(w["name"]) | set(w["category"])
    chars -= {"\n", "\t", "\\"}
    chars.add("\\")
    return "".join(sorted(chars))


def check_coverage(font: Path, charset: str) -> None:
    from fontTools.ttLib import TTFont
    cmap = TTFont(str(font)).getBestCmap()
    missing = [c for c in charset if ord(c) not in cmap and c != " "]
    if missing:
        listing = " ".join(f"{c}(U+{ord(c):04X})" for c in missing)
        fail("字体缺少这些字：" + listing + "\n请换掉这些字，或用 --font 指定覆盖它们的字体")


def lv_font_conv_cmd() -> list[str]:
    exe = shutil.which("lv_font_conv")
    if exe:
        return [exe]
    npx = shutil.which("npx")
    if not npx:
        fail("生成中文字体需要 Node.js（npx）或已安装的 lv_font_conv")
    return [npx, "--yes", LV_FONT_CONV]


def write_fonts(charset: str, font: Path, out_dir: Path, force: bool) -> bool:
    stamp_path = out_dir / "font_charset.txt"
    digest = hashlib.sha256((charset + "|" + font.name + "|" + repr(FONT_SPECS)).encode()).hexdigest()[:16]
    header = f"# {digest} 由 tools/weapon_import.py 生成：字体收录的字符（每行一个码点）\n"
    body = "".join(f"U+{ord(c):04X} {c}\n" for c in charset)
    if not force and stamp_path.exists() and stamp_path.read_text(encoding="utf-8").startswith(f"# {digest} "):
        if all((out_dir / f"{n}.c").exists() for n, _, _ in FONT_SPECS):
            return False
    if not font.is_file():
        fail(f"找不到字体文件 {font}")
    check_coverage(font, charset)
    cmd = lv_font_conv_cmd()
    for name, size, symbols in FONT_SPECS:
        sym = symbols if symbols is not None else charset
        with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as f:
            f.write(sym)
        args = cmd + ["--font", str(font), "--symbols", sym, "--size", str(size), "--bpp", "4",
                      "--format", "lvgl", "--no-compress", "--lv-font-name", name,
                      "--lv-include", "lvgl.h", "-o", str(out_dir / f"{name}.c")]
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode != 0:
            fail(f"lv_font_conv 失败（{name}）：{r.stderr.strip() or r.stdout.strip()}")
    stamp_path.write_text(header + body, encoding="utf-8")
    return True


# ----------------------------------------------------------------------------
# previews
# ----------------------------------------------------------------------------

def checker(size, cell=8):
    img = Image.new("RGBA", size, (40, 44, 52, 255))
    d = ImageDraw.Draw(img)
    for y in range(0, size[1], cell):
        for x in range(0, size[0], cell):
            if (x // cell + y // cell) % 2:
                d.rectangle([x, y, x + cell - 1, y + cell - 1], fill=(52, 57, 66, 255))
    return img


def write_layer_preview(w: dict, out: Path) -> None:
    src = w["_src"]
    sc = 520 / src.width
    left = checker((520, round(src.height * sc)))
    left.alpha_composite(resize_rgba(src, left.size))
    d = ImageDraw.Draw(left)
    d.polygon([(x * sc, y * sc) for x, y in w["_mag_poly"]], outline=(255, 70, 70), width=3)
    if w["_slide_poly"]:
        d.polygon([(x * sc, y * sc) for x, y in w["_slide_poly"]], outline=(80, 160, 255), width=3)

    def to_src(p):
        bx, by = w["_body_off"]
        return ((p[0] + bx) / w["_scale"] + w["_crop"][0]) * sc, ((p[1] + by) / w["_scale"] + w["_crop"][1]) * sc

    for p, col in ((w["muzzle"], (255, 210, 60)), (w["eject"], (90, 230, 120))):
        x, y = to_src(p)
        d.ellipse([x - 6, y - 6, x + 6, y + 6], outline=col, width=3)

    tiles = [("枪身", w["body"]), ("弹匣", w["mag"])] + ([("套筒", w["slide"])] if w["slide"] else [])
    tw = sum(t.width + 16 for _, t in tiles) + 16
    th = max(t.height for _, t in tiles) + 32
    right = checker((max(tw, 200), th))
    x = 16
    for _, t in tiles:
        right.alpha_composite(t, (x, 16))
        x += t.width + 16
    canvas = Image.new("RGBA", (left.width + right.width + 24, max(left.height, right.height) + 16), (24, 26, 30, 255))
    canvas.alpha_composite(left, (8, 8))
    canvas.alpha_composite(right, (left.width + 16, 8))
    canvas.convert("RGB").save(out / f"{w['id']}-layers.png")


def write_anim_previews(weapons: list[dict], preview: Path, out_dir: Path) -> bool:
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("提示：没找到 C 编译器，跳过动画 GIF 预览")
        return False
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "weapon_preview"
        args = [cc, "-std=c11", "-O2", f"-I{ROOT / 'main'}", str(ROOT / "tools" / "weapon_preview.c"),
                str(ROOT / "main" / "weapon_model.c"), str(out_dir / "weapon_data.c"), "-o", str(exe), "-lm"]
        r = subprocess.run(args, capture_output=True, text=True)
        if r.returncode != 0:
            fail("编译动画预览失败：" + r.stderr[-2000:])
        for i, w in enumerate(weapons):
            frames_dir = Path(tmp) / w["id"]
            frames_dir.mkdir()
            r = subprocess.run([str(exe), str(i), str(frames_dir)], capture_output=True, text=True)
            if r.returncode != 0:
                fail("动画预览运行失败：" + r.stderr)
            files = sorted(frames_dir.glob("*.ppm"))
            frames = [Image.open(f).convert("RGB") for f in files]
            frames[0].save(preview / f"{w['id']}-anim.gif", save_all=True, append_images=frames[1:],
                           duration=20, loop=0, optimize=False)
    return True


# ----------------------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description="导入武器图片，生成 AI Passport 武器模拟器素材")
    ap.add_argument("--manifest", type=Path, default=ROOT / "assets/weapons/weapons.json")
    ap.add_argument("--out", type=Path, default=ROOT / "main/generated")
    ap.add_argument("--preview", type=Path, default=ROOT / "build/weapon-preview")
    ap.add_argument("--font", type=Path, default=ROOT / "assets/fonts/PassportCJKSans-Bold-GB2312.otf")
    ap.add_argument("--force-fonts", action="store_true", help="字符没变也重新生成字体")
    ap.add_argument("--no-anim", action="store_true", help="不生成动画 GIF 预览")
    args = ap.parse_args()
    if Image is None:
        print("需要 Pillow：pip install pillow fonttools", file=sys.stderr)
        return 1
    try:
        manifest = read_manifest(args.manifest)
        weapons = []
        for w in manifest:
            print(f"处理 {w['id']} …", flush=True)
            weapons.append(build_weapon(w, args.manifest.parent, MANIFEST_ART))
        total = write_weapon_data(weapons, args.out / "weapon_data.c", MANIFEST_ART)
        charset = build_charset(weapons, ROOT / "main")
        regenerated = write_fonts(charset, args.font, args.out, args.force_fonts)
        args.preview.mkdir(parents=True, exist_ok=True)
        for w in weapons:
            write_layer_preview(w, args.preview)
        anim = False if args.no_anim else write_anim_previews(weapons, args.preview, args.out)
    except ImportError_ as e:
        print(f"导入失败：{e}", file=sys.stderr)
        return 1
    print(f"完成：{len(weapons)} 把武器，素材 {total / 1024:.0f} KB；"
          f"字体{'已重新生成' if regenerated else '无需更新'}（{len(charset)} 个字符）")
    print(f"预览：{args.preview}/<id>-layers.png" + ("、<id>-anim.gif" if anim else ""))
    for w in weapons:
        print(f"  {w['id']}: 枪身 {w['body'].width}x{w['body'].height}，弹匣 {w['mag'].width}x{w['mag'].height}"
              + (f"，套筒 {w['slide'].width}x{w['slide'].height}" if w['slide'] else "")
              + f"，枪口 {w['muzzle']}，抛壳口 {w['eject']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
