#!/usr/bin/env python3
"""Procedural weapon sound effects for the weapon simulator.

Every sound is synthesised from filtered noise, swept sines and short resonant
"clacks" -- no recorded samples, so there is nothing to license.  Output is
16 kHz / 16-bit signed / mono PCM, the format the firmware mixer plays.

weapon_import.py calls :func:`weapon_sounds` for every weapon.  A manifest entry
may pick a preset and tweak it::

    "sound": {"preset": "rifle_556", "pitch": 1.05, "tail": 0.3}

Run directly to audition everything as WAV files::

    python3 tools/sfx_synth.py build/sfx-preview
"""
from __future__ import annotations

import sys
import wave
from pathlib import Path

RATE = 16000

# Gunshot presets.  A real report is broadband noise, not a pitched tone, so every
# component is filtered noise (no sine oscillators -- those made it sound like a
# wood block):
#   blast   : white noise, low-passed at blast_fc, two-stage decay d1 (snap) / d2 (body)
#   crack   : high-passed noise spike (supersonic crack), crack_d decay
#   thump   : very low-passed noise (~thump_fc) -- the chest punch; clipped so the
#             tiny speaker still reproduces it as harmonics
#   tail    : darker noise swell (room / outdoor reflections), tail_d decay
#   action  : short high-passed noise tick (bolt / slide), only where it is audible
#   lp      : final low-pass (suppressor); drive = clipping amount (recordings clip)
PRESETS: dict[str, dict] = {
    "pistol_9mm": dict(len=0.32, blast=1.0, blast_fc=4200, d1=0.004, d2=0.016, crack=0.5, crack_d=0.0015,
                       thump=0.9, thump_fc=260, thump_d=0.022, tail=0.07, tail_d=0.09,
                       action=0.0, action_t=0.0, lp=0, drive=2.8),
    "pistol_auto": dict(len=0.24, blast=1.0, blast_fc=4500, d1=0.0035, d2=0.013, crack=0.5, crack_d=0.0015,
                        thump=0.85, thump_fc=280, thump_d=0.02, tail=0.06, tail_d=0.07,
                        action=0.0, action_t=0.0, lp=0, drive=2.8),
    "smg_9mm": dict(len=0.26, blast=1.0, blast_fc=3800, d1=0.004, d2=0.014, crack=0.4, crack_d=0.0015,
                    thump=0.9, thump_fc=250, thump_d=0.02, tail=0.06, tail_d=0.075,
                    action=0.18, action_t=0.030, lp=0, drive=2.8),
    "rifle_556": dict(len=0.40, blast=1.0, blast_fc=5500, d1=0.003, d2=0.018, crack=1.0, crack_d=0.0012,
                      thump=1.0, thump_fc=220, thump_d=0.026, tail=0.08, tail_d=0.12,
                      action=0.0, action_t=0.0, lp=0, drive=3.2),
    "rifle_58": dict(len=0.40, blast=1.0, blast_fc=6000, d1=0.003, d2=0.017, crack=1.1, crack_d=0.0012,
                     thump=0.95, thump_fc=230, thump_d=0.025, tail=0.08, tail_d=0.11,
                     action=0.0, action_t=0.0, lp=0, drive=3.2),
    "battle_762": dict(len=0.50, blast=1.0, blast_fc=4200, d1=0.004, d2=0.026, crack=1.0, crack_d=0.0015,
                       thump=1.3, thump_fc=170, thump_d=0.04, tail=0.1, tail_d=0.16,
                       action=0.0, action_t=0.0, lp=0, drive=3.5),
    "suppressed_rifle": dict(len=0.26, blast=1.0, blast_fc=1500, d1=0.004, d2=0.016, crack=0.15, crack_d=0.001,
                             thump=0.8, thump_fc=200, thump_d=0.022, tail=0.03, tail_d=0.05,
                             action=0.45, action_t=0.012, lp=2200, drive=2.2, peak=0.6),
    # 带消音器的冲锋枪：爆音压低变闷，枪机撞击声反而明显
    "suppressed_smg": dict(len=0.20, blast=1.0, blast_fc=1800, d1=0.0035, d2=0.014, crack=0.1, crack_d=0.001,
                           thump=0.8, thump_fc=260, thump_d=0.02, tail=0.04, tail_d=0.05,
                           action=0.55, action_t=0.010, lp=2600, drive=2.4, peak=0.6),
    # 12 号霰弹：更宽厚、更长的轰鸣和混响
    "shotgun_12g": dict(len=0.60, blast=1.0, blast_fc=3200, d1=0.005, d2=0.032, crack=0.6, crack_d=0.002,
                        thump=1.5, thump_fc=140, thump_d=0.05, tail=0.12, tail_d=0.18,
                        action=0.0, action_t=0.0, lp=0, drive=3.8),
}

# Default preset per wpn_group_t (pistol, assault, battle, smg, shotgun).
GROUP_PRESET = ["pistol_9mm", "rifle_556", "battle_762", "smg_9mm", "shotgun_12g"]


def _np():
    try:
        import numpy as np
        from scipy import signal
    except ImportError:  # pragma: no cover - reported to the user
        raise SystemExit("音效合成需要 numpy 和 scipy：pip install numpy scipy")
    return np, signal


def _filt(sig, kind: str, fc, order: int = 2):
    np, signal = _np()
    nyq = RATE / 2
    if kind == "band":
        lo, hi = fc
        b, a = signal.butter(order, [max(20, lo) / nyq, min(hi, nyq * 0.95) / nyq], btype="band")
    else:
        b, a = signal.butter(order, min(fc, nyq * 0.95) / nyq, btype=kind)
    return signal.lfilter(b, a, sig)


def _env(t, attack: float, decay: float):
    np, _ = _np()
    return (1 - np.exp(-t / max(attack, 1e-5))) * np.exp(-t / max(decay, 1e-5))


def _clack(n: int, at: float, freqs, decay: float, rng, level: float = 1.0):
    """A metallic impact: a hard noise tick plus noise band-passed around each
    resonance (noise, not sines, so it reads as metal rather than wood)."""
    np, _ = _np()
    out = np.zeros(n)
    i0 = int(at * RATE)
    if i0 >= n:
        return out
    m = n - i0
    t = np.arange(m) / RATE
    tick = _filt(rng.standard_normal(m), "high", 2500) * _env(t, 0.0001, 0.0012)
    ring = np.zeros(m)
    for k, f in enumerate(freqs):
        ring += _filt(rng.standard_normal(m), "band", (f * 0.92, f * 1.08)) * (0.7 ** k)
    ring *= _env(t, 0.0002, decay) * 2.5
    out[i0:] = level * (tick * 1.4 + ring)
    return out


def _finish(y, drive: float, peak: float = 0.95):
    np, _ = _np()
    m = np.max(np.abs(y)) or 1.0
    y = np.tanh(drive * y / m) / np.tanh(drive)
    fade = min(len(y), int(0.02 * RATE))
    y[-fade:] *= np.linspace(1, 0, fade)
    m = np.max(np.abs(y)) or 1.0
    return y / m * peak


def gunshot(p: dict, seed: int = 1, pitch: float = 1.0):
    np, _ = _np()
    rng = np.random.default_rng(seed)
    n = int(p["len"] * RATE)
    t = np.arange(n) / RATE
    two_stage = lambda d1, d2: (1 - np.exp(-t / 0.00015)) * (0.65 * np.exp(-t / d1) + 0.35 * np.exp(-t / d2))  # noqa: E731

    blast = _filt(rng.standard_normal(n), "low", p["blast_fc"] * pitch, 2) * two_stage(p["d1"], p["d2"]) * p["blast"]
    crack = _filt(rng.standard_normal(n), "high", 3000) * _env(t, 0.00005, p["crack_d"]) * p["crack"]
    thump = _filt(rng.standard_normal(n), "low", p["thump_fc"] * pitch, 4)
    thump = thump / (np.max(np.abs(thump[: int(0.03 * RATE)])) or 1) * _env(t, 0.001, p["thump_d"]) * p["thump"]
    td = np.clip(t - 0.006, 0, None)
    tail = _filt(rng.standard_normal(n), "band", (250, 2200)) * _env(td, 0.012, p["tail_d"]) * (t > 0.006) * p["tail"]
    for delay, g in ((0.029, 0.14), (0.063, 0.07), (0.11, 0.035)):   # 地面/墙面反射
        k = int(delay * RATE)
        tail[k:] += _filt(blast[: n - k], "low", 2500) * g

    y = blast + crack + thump * 1.2 + tail
    if p["action"]:
        y += _clack(n, p["action_t"], (3200 * pitch, 5100 * pitch), 0.004, rng, p["action"])
    if p["lp"]:
        y = _filt(y, "low", p["lp"], 2)
    y = y - _filt(y, "low", 60, 1)       # 去掉直流 / 次声，小喇叭放不出来只会削波
    return _finish(y, p["drive"], p.get("peak", 0.95))


def handling(kind: str, small: bool, seed: int = 7):
    """Magazine / bolt sounds.  small = pistol-size parts (higher, shorter)."""
    np, _ = _np()
    rng = np.random.default_rng(seed + (100 if small else 0))
    k = 1.3 if small else 1.0
    if kind == "dry":
        n = int(0.07 * RATE)
        y = _clack(n, 0.002, (3800 * k, 5600 * k), 0.006, rng, 1.0)
        return _finish(y, 1.5, 0.7)
    if kind == "mag_out":
        n = int(0.20 * RATE)
        t = np.arange(n) / RATE
        y = _clack(n, 0.003, (2900 * k, 4300 * k), 0.006, rng, 0.8)          # release button
        slide = _filt(rng.standard_normal(n), "band", (900 * k, 3000 * k)) * _env(np.clip(t - 0.03, 0, None), 0.01, 0.05) * (t > 0.03)
        y += slide * 0.35
        return _finish(y, 1.6, 0.75)
    if kind == "mag_in":
        n = int(0.16 * RATE)
        y = _clack(n, 0.002, (1700 * k, 2600 * k, 3900 * k), 0.014, rng, 1.0)  # seat
        y += _clack(n, 0.030, (3300 * k, 5000 * k), 0.006, rng, 0.45)          # catch
        return _finish(y, 1.8, 0.85)
    if kind == "rack":
        n = int(0.20 * RATE)
        y = _clack(n, 0.004, (1400 * k, 2300 * k, 3500 * k), 0.018, rng, 1.0)  # bolt slams home
        y += _clack(n, 0.022, (2600 * k, 4100 * k), 0.008, rng, 0.35)
        return _finish(y, 2.0, 0.9)
    raise ValueError(kind)


def to_pcm16(y) -> bytes:
    np, _ = _np()
    return (np.clip(y, -1, 1) * 32000).astype("<i2").tobytes()


def weapon_sounds(w: dict, group: int, seed: int) -> dict[str, bytes]:
    """Return {'shot','mag_out','mag_in','rack'} PCM for one manifest entry."""
    cfg = dict(w.get("sound") or {})
    name = cfg.pop("preset", GROUP_PRESET[group] if 0 <= group < len(GROUP_PRESET) else "rifle_556")
    if name not in PRESETS:
        raise SystemExit(f"{w.get('id')}: sound.preset 只能是 {', '.join(PRESETS)}")
    pitch = float(cfg.pop("pitch", 1.0))
    p = dict(PRESETS[name])
    for key, val in cfg.items():
        if key not in p:
            raise SystemExit(f"{w.get('id')}: sound 不认识的参数 {key}")
        p[key] = float(val)
    small = group in (0,)
    return {
        "shot": to_pcm16(gunshot(p, seed, pitch)),
        "mag_out": to_pcm16(handling("mag_out", small)),
        "mag_in": to_pcm16(handling("mag_in", small)),
        "rack": to_pcm16(handling("rack", small)),
    }


def dry_click() -> bytes:
    return to_pcm16(handling("dry", False))


def write_wav(path: Path, pcm: bytes) -> None:
    with wave.open(str(path), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes(pcm)


def main(argv: list[str]) -> int:
    out = Path(argv[1] if len(argv) > 1 else "build/sfx-preview")
    out.mkdir(parents=True, exist_ok=True)
    for i, name in enumerate(PRESETS):
        write_wav(out / f"shot-{name}.wav", to_pcm16(gunshot(PRESETS[name], i + 1)))
    for kind in ("mag_out", "mag_in", "rack", "dry"):
        for small in (False, True):
            write_wav(out / f"{kind}{'-small' if small else ''}.wav", to_pcm16(handling(kind, small)))
    print(f"写入 {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
