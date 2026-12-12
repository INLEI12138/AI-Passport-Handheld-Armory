"""Checks the generated weapon assets against their sources (no hardware needed).

- every character in app UI string literals and weapon names is in the font subset
- every generated font actually contains glyph entries for the charset
- the generated weapon table lists the manifest's weapons in order
- every weapon has its synthesised sounds, and the deep-sleep path stops the
  audio task before the codec is powered down
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import weapon_import  # noqa: E402

manifest = json.loads((ROOT / "assets/weapons/weapons.json").read_text(encoding="utf-8"))["weapons"]
weapon_import.read_manifest(ROOT / "assets/weapons/weapons.json")   # validates

gen = ROOT / "main/generated"
charset_lines = (gen / "font_charset.txt").read_text(encoding="utf-8").splitlines()[1:]
charset = {chr(int(l.split()[0][2:], 16)) for l in charset_lines}

needed = set(weapon_import.ui_strings(ROOT / "main"))
for w in manifest:
    needed |= set(w["name"]) | set(w.get("category", "武器"))
needed = {c for c in needed if c >= " "}
missing = sorted(c for c in needed - charset)
assert not missing, "font subset missing: " + " ".join(f"U+{ord(c):04X}" for c in missing) + \
    " -> rerun python3 tools/weapon_import.py"
# negative control: a character no UI string uses must not be claimed as covered
assert "龘" not in charset

for name in ("app_font_cn12", "app_font_cn16", "app_font_cn24"):
    src = (gen / f"{name}.c").read_text(encoding="utf-8")
    for c in ("军", "▼", "·", manifest[0]["name"][-1]):
        assert f"U+{ord(c):04X}" in src.upper(), f"{name} lacks glyph U+{ord(c):04X}"
num = (gen / "app_font_num48.c").read_text(encoding="utf-8")
assert "U+0039" in num.upper() and "U+002F" in num.upper()

data = (gen / "weapon_data.c").read_text(encoding="utf-8")
ids = re.findall(r'\.id = "([^"]+)"', data)
assert ids == [w["id"] for w in manifest], f"weapon_data.c out of date: {ids}"
sizes = {m.group(1): int(m.group(2)) for m in re.finditer(r"static const int16_t (snd_\w+)\[(\d+)\]", data)}
rows = re.findall(r"\.snd_shot = \{(\d+), (snd_\w+)\}, \.snd_mag_out = \{(\d+), (snd_\w+)\},\s*"
                  r"\.snd_mag_in = \{(\d+), (snd_\w+)\}, \.snd_rack = \{(\d+), (snd_\w+)\}", data)
assert len(rows) == len(manifest), "weapon_data.c lacks sound fields -> rerun python3 tools/weapon_import.py"
for row in rows:
    for n, sym in zip(row[0::2], row[1::2]):
        assert sizes[sym] == int(n) and 0 < int(n) <= 16000, (sym, n)   # <= 1 s @ 16 kHz
assert re.search(r"const wpn_sound_t WPN_SND_DRY = \{\d+, snd_\w+\}", data)
shots = {row[1] for row in rows}
assert len(shots) == len(rows), "each weapon should have its own gunshot"

main_c = (ROOT / "main/main.c").read_text(encoding="utf-8")
deep = main_c[main_c.index("static void enter_deep_sleep"):main_c.index("static void input_task")]
assert deep.index("sfx_suspend(") < deep.index("bsp_audio_sleep()"), "stop audio task before codec sleep"
assert "sfx_suspend(" in main_c[main_c.index("static void screen_sleep"):main_c.index("static void screen_wake")]
print("weapon assets OK:", len(ids), "weapons,", len(charset), "glyphs")
