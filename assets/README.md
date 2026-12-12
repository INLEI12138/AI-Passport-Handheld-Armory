<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Assets

This directory stores reusable fonts, images, music, sound effects, and battery profiles, organized by asset type.

Keep each asset in the matching subdirectory and document its destination, naming, integration method, and source/license. Do not mix binary assets with Markdown documentation.

## Fonts

Store reusable font files and generated font sources in `fonts/`.

- Use descriptive names that include the family, weight, size, and format when relevant.
- Document the source, license, character range, conversion command, and expected destination.
- Check Flash and internal-RAM impact before adding a font; the ESP32-C3 has no PSRAM.
- Do not commit fonts whose license does not permit redistribution.

### Weapon simulator font

[`fonts/PassportCJKSans-Bold-GB2312.otf`](fonts/PassportCJKSans-Bold-GB2312.otf) (about 1.5 MB)
is a subset of Adobe Source Han Sans CN Bold (`adobe-fonts/source-han-sans`, `release`
branch, `SubsetOTF/CN`): all 7,540 GB2312 characters plus UI symbols such as `·▼▲▶◀•…—–`,
produced with fontTools `pyftsubset --no-hinting --layout-features=''`. As the SIL OFL 1.1
requires for the reserved font name "Source", the subset is renamed "Passport CJK Sans";
the licence text is in [`fonts/PassportCJKSans-OFL.txt`](fonts/PassportCJKSans-OFL.txt).

The firmware does not embed this file. `tools/weapon_import.py` collects the characters
used by UI strings and weapon names, checks glyph coverage, and runs `lv_font_conv@1.5.3`
to generate `main/generated/app_font_cn16.c`, `app_font_cn24.c` and `app_font_num48.c`
(4 bpp, uncompressed); the character list is written to `main/generated/font_charset.txt`.

## Images

Store reusable source images and generated display assets in `images/`.

| File | Dimensions and format | Use and source |
| --- | --- | --- |
| [`images/home.jpg`](images/home.jpg) | 3840 × 2160, JPEG | Product hero image embedded in both project README files to foreground AI Passport and its open, maker-oriented identity. |
| [`images/readme-hardware-specs.png`](images/readme-hardware-specs.png) | 2172 × 724, PNG RGBA | Optional technical infographic retained as a reference asset; it is no longer used as the homepage hero. Generated for this repository with the built-in image generation tool on 2026-09-17; the six labels and values were checked against the documented hardware contract. |
| [`images/logo-wordmark.png`](images/logo-wordmark.png) | 1648 × 336, PNG RGBA | Transparent black wordmark extracted from the repository's original `images/logo.png`; embedded in both project README files for light backgrounds. |
| [`images/logo-wordmark-dark.png`](images/logo-wordmark-dark.png) | 1648 × 336, PNG RGBA | White version of the extracted wordmark, used by the README `<picture>` element when GitHub is in dark mode. |

- Use descriptive names and document dimensions, pixel format, conversion steps, and destination.
- Prefer formats suitable for the 240 × 320 RGB565 display and account for Flash and internal RAM.
- Preserve editable sources where licensing permits, and record the source and license.
- Never commit device QR secrets, credentials, or personal data in images.

### Weapon pictures (weapons)

`weapons/weapons.json` is the weapon import manifest and `weapons/user/` is where source
photos go for import; third-party product photos are not published with the repository
(`.gitignore` excludes them) — only `aa12-mag-drawn.png`, drawn by `tools/draw_box_mag.py`, is tracked. Weapon sounds are not stored as media: the importer synthesises
them procedurally with `tools/sfx_synth.py` (16 kHz, 16-bit, mono PCM) and writes them into
the generated sources, so no third-party recordings are involved. The importer splits each picture into RGB565A8 body,
magazine and slide layers in `main/generated/weapon_data.c`; see the root README.

## Music and sound effects

Store reusable music and sound-effect sources in `music/`.

- Document the source, license, sample rate, bit depth, channels, conversion command, and destination.
- Prefer 16 kHz, 16-bit mono PCM when it matches the current BSP audio path.
- Check Flash and internal-RAM cost before embedding audio; stream or chunk long recordings.
- Do not commit media without redistribution permission.

## Battery profiles

[`battery/wanli-500mah-profile2-xil40x-20261020.txt`](battery/wanli-500mah-profile2-xil40x-20261020.txt)
contains the supplied CW2017 profile for the Wanli New Energy 500 mAh cell
(profile2, XIL40X, 2026-10-20). It is an unchanged copy of the project-supplied
file, retained at the maintainer's request for this firmware update. Its
original filename is recorded in the paired Chinese document. No separate
license was included in the supplied file.

The format is 80 lines of two hexadecimal digits, one byte per line in register
order. The BSP embeds those bytes in `components/bsp/src/bsp_battery.c`; the
host gate checks the source file and initializer for an exact match. Text-file
SHA-256: `7ea96eba4634f4495a37c25ffacd54c1deaa0693b162c892d671a2ba68460919`.
Decoded 80-byte SHA-256:
`fa7365671093ef449c5bdcfb4adb279e3d275f888109f50b6b2f21e9b96220d5`.
This is a fuel-gauge profile, not a charging configuration or a generic profile
for every 500 mAh cell; see the [hardware guide](../docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.md#9-cw2017-fuel-gauge).
