# AI Passport Handheld Armory

English | [中文](README.zh_CN.md)

Turn the FoloToy AI Passport (ESP32-C3, 240×320 screen, three buttons) into a pocket shooting range. Side-view pixel art, with animated firing, shell ejection and reloads, and every gun has its own synthesised gunshot.

![Screens](media/screens.png)

The UI comes in **Chinese and English** builds from the same source; see [Flashing](#flashing).

## Weapons

12 guns in 5 categories:

| Category | Weapons |
| --- | --- |
| Pistols | GLOCK 18C (full-auto capable), P320 |
| Assault rifles | X95, MCX, QBZ-191, AK-47 |
| Battle rifles | XM7 (suppressed), G28 |
| SMGs | MP5, Vector, MP7A1 |
| Shotguns | AA-12 (full-auto, ejects red shotgun shells) |

![Pixel weapon gallery](media/gallery.png)

| AK-47: rock-in magazine | GLOCK 18C: slide recoil, barrel tilt | AA-12: red shotgun shells |
| --- | --- | --- |
| ![](media/ak47-anim.gif) | ![](media/glock18c-anim.gif) | ![](media/aa12-anim.gif) |

## Flashing

Prebuilt merged images are included; flash either one in one piece at address **0x0**:

| UI language | Firmware |
| --- | --- |
| English | [`firmware/AI-Passport-Armory-full-0x0-en.bin`](firmware/AI-Passport-Armory-full-0x0-en.bin) |
| Chinese | [`firmware/AI-Passport-Armory-full-0x0.bin`](firmware/AI-Passport-Armory-full-0x0.bin) |

![English UI](media/screens-en.png)

- The device uses the ESP32-C3's native USB (USB Serial/JTAG), so the baud rate doesn't affect the connection; 460800 is a typical flashing speed. If the device doesn't show up, make sure the USB cable carries data, try another USB port, and check Device Manager for a new serial port.
- Command line:

  ```bash
  esptool.py --chip esp32c3 write_flash 0x0 firmware/AI-Passport-Armory-full-0x0-en.bin
  ```

- Or use Espressif's browser-based esptool (Chrome / Edge): pick the port, set the address to `0x0` and choose the bin file.

## Controls

The three buttons on the right side are ▲, ▼ and OK, from top to bottom.

| Screen | ▲ | ▼ | OK |
| --- | --- | --- | --- |
| Categories | Previous category | Next category | Open that category's armory / the settings page |
| Settings | Volume +1 | Volume −1 (0 = mute) | Save and return to categories |
| Armory (pick a gun) | Previous gun in the category; long-press: back to categories | Next gun in the category | Equip and go to the range |
| Range (shooting) | Click: switch fire mode; long-press: open the weapon menu | Reload | Hold: pull the trigger |
| Weapon menu | Move up; long-press: close the menu | Move down | Equip the selected gun (lists guns in the same category, then "back to armory" and "choose category") |

- On the range, small grey hints on the right edge of the screen line up with the three buttons ("switch mode / hold to exit", "reload", "fire"). They hide while you hold the trigger and come back 0.7 s after release.

![Key hints](media/key-hints.png)

- Fire modes:
  - Semi-auto: one shot per press.
  - Full-auto: keeps firing while held, at each gun's rate of fire; the Vector and GLOCK 18C fire at 1,200 rounds per minute.
  - Default mode: the rifles (X95, MCX, XM7, QBZ-191, AK-47) plus the Vector and MP7 start in full-auto; the GLOCK 18C, MP5 and AA-12 start in semi-auto; the G28 and P320 are semi-auto only.
- When the magazine runs dry, the ammo count turns red and blinks. Guns with a slide lock back (slide held to the rear) and release automatically after a reload.

## Features

- **Reloads**:
  - Straight magazines slide out of and into the magazine well.
  - The AK-47 and QBZ-191 rock in: the old magazine rocks forward and drops, and the new one hooks its front lip in, then swings back into place.
  - Pistol magazines drop out along the grip angle.
- **Bolts and slides**:
  - On many rifles and SMGs, the dust cover pops open when firing, the bolt cycles inside the ejection port, and shells fly out of the port.
  - Pistol slides recoil; the GLOCK 18C barrel tilts up slightly as the slide moves back.
  - At high full-auto rates, motion ghosts on the slide show it cycling fast.
- **Shell casings** match the calibre: short for pistols/SMGs, medium for rifles, long for battle rifles. Shotgun shells are thicker, with a red plastic hull and a brass head.
- **Sound**:
  - Gunshots are synthesised per calibre: 9mm, 5.56/5.8, 7.62, suppressed rifle, suppressed SMG and 12-gauge. There are also sounds for magazine release, magazine seating, bolt return and dry fire.
  - In full-auto, sounds overlap, and each shot varies slightly in pitch.
  - Each shot is scheduled at its theoretical firing time. If one frame spans several shot intervals, all shots due in that frame are fired, so the rhythm matches the rate of fire regardless of the screen's frame rate.
- **Settings**: "Settings" is at the bottom of the category list. Volume has 11 steps (0–10, 3 dB each); each change plays the current gun's shot as a preview, and the level is saved in NVS so it survives power-off.
- **Power saving**:
  - The audio codec sleeps and wakes only to play sound.
  - The screen turns off after 30 s without input. Press any button to wake it; that press only wakes the screen and won't fire or switch guns.
  - After 2 more minutes idle, the device enters deep sleep; any button wakes it back to the same gun and screen.

## About the assets

- **The real-gun photos are not in this repository.** The source photos used for import are third-party product pictures, and `.gitignore` excludes `assets/weapons/user/`. Only the importer's output, redrawn as pixel art, is published:
  - `main/generated/weapon_data.c`, used to build the firmware.
  - `assets/weapons/pixel/`, one preview image per gun.

  Building needs no source photos. To re-import or change a gun, put your own pictures in `assets/weapons/user/` locally, using the file names given by `image` / `mag.image` in `assets/weapons/weapons.json`.
- `assets/weapons/user/aa12-mag-drawn.png` is drawn by `tools/draw_box_mag.py` and is original to this project.
- All gunshots and reload sounds are generated procedurally by `tools/sfx_synth.py`; no recordings are used.
- The CJK font is a GB2312 subset of Source Han Sans (SIL OFL 1.1, licence in `assets/fonts/`).

## Importing your own weapon

1. Prepare a side view with the muzzle pointing right (add `"flip": true` if it points left), as a transparent PNG or on a plain background, and put it in `assets/weapons/user/`.
2. Add an entry to `assets/weapons/weapons.json`:

   ```json
   {
     "id": "my-gun",
     "name": "My Pistol",
     "category": "手枪",
     "image": "user/my-gun.png",
     "capacity": 17,
     "rpm": 450,
     "modes": ["semi"],
     "mag": { "box": [140, 262, 160, 148], "inside_grip": true },
     "slide": { "box": [116, 92, 520, 98] }
   }
   ```

   Common fields (coordinates are source-image pixels):

   | Field | Meaning |
   | --- | --- |
   | `mag.box` / `mag.poly` | Hand-framed magazine `[x, y, w, h]`, or a polygon `[[x,y], …]` for curved magazines (required) |
   | `mag.image` | A separate magazine picture used for the drop/insert animation; fine-tune with `angle`, `scale`, `offset`, `brightness`, `saturation`; `background: "saturated"` cuts a coloured magazine off a speckled background |
   | `mag.style` | `straight` (default) or `rock` (AK-style rock-in); `mag.pivot` sets the front hook point |
   | `mag.inside_grip` / `mag.drop_angle` | Pistol magazine hidden in the grip; angle along which the magazine slides out |
   | `mag.grow` | Grow the magazine frame by a few pixels to remove leftover outline slivers on the body |
   | `slide.box` | Slide frame; enables slide cycling and slide lock |
   | `port.box` | Ejection port: dust cover opens, bolt cycles, shells eject from here |
   | `group` | `pistol` / `assault` / `battle` / `smg` / `shotgun`; inferred from `category` if omitted |
   | `modes` / `default_mode` | `semi` / `burst` / `auto`, and the mode used when entering the range |
   | `sound` | `{"preset": …, "pitch": 1.0}`; presets: `pistol_9mm`, `pistol_auto`, `smg_9mm`, `rifle_556`, `rifle_58`, `battle_762`, `suppressed_rifle`, `suppressed_smg`, `shotgun_12g` |
   | `shell` | Casing look `{"len", "thick", "color", "head"}` |
   | `crop` / `rotate` / `coords` / `erase` | Crop, straighten a tilted photo, give coordinates in the original image, paint out watermarks |
   | `attachments` | Cut accessories (optics, suppressors…) from other pictures and mount them |
   | `art` | Pixel-art palette tweaks: `warm`, `remap`, `steel_hues` |
   | `desaturate` | `{"keep": [polygons…]}`: desaturate everything outside the polygons to remove rust |
   | `recoil` / `muzzle` / `eject` | Recoil amount, muzzle and ejection points |

3. Run the importer (needs Python 3 and `pip install pillow fonttools numpy scipy`; Node.js when new glyphs are needed):

   ```bash
   python3 tools/weapon_import.py
   ```

   Previews go to `build/weapon-preview/`: `<id>-layers.png` shows the frames and layers, and `<id>-anim.gif` shows the firing and reload animation.
4. Build the merged firmware (ESP-IDF v5.5.3):

   ```bash
   source <ESP-IDF-v5.5.3>/export.sh
   ./tools/validate.sh --firmware                # Chinese UI: build/FoloToy-AI-Passport-full.bin
   APP_LANG=en ./tools/validate.sh --firmware    # English UI: build/FoloToy-AI-Passport-full-en.bin
   ```

   The UI language is a build-time option (`APP_LANGUAGE` in `main/Kconfig.projbuild`; the English build adds `sdkconfig.lang_en`). Every UI string is written once as `TR("中文", "English")` (`main/app_lang.h`). English category names are generated by the importer from `category`; add `"category_en"` to a manifest entry if the lookup has no match.

## Code layout

| Path | Contents |
| --- | --- |
| `main/app_ui.c` | LVGL UI: categories, settings, armory and range screens |
| `main/app_lang.h`, `main/Kconfig.projbuild` | Build-time UI language (Chinese / English) |
| `main/weapon_model.c/.h` | Firing/reload state machine and animation poses; pure logic with host tests |
| `main/sfx.c/.h`, `main/sfx_mix.c/.h` | Audio task and mixer (voice overlap, scheduling at theoretical fire times, measured sample-rate correction) |
| `main/main.c` | BSP init, button queue, screen-off and deep sleep |
| `main/generated/` | Importer output: pixel layers, sounds and font subsets (do not edit by hand) |
| `tools/weapon_import.py` | PC-side importer |
| `tools/sfx_synth.py` | Gunshot synthesis |
| `tools/weapon_preview.c` | PC-side animation preview renderer |
| `tests/` | Host unit tests; `./tools/validate.sh` runs every check |

## Credits and licence

- Built on the BSP and project of [FoloToy AI Passport](https://gitee.com/FoloToy/ai-passport) (MIT License, see [LICENSE](LICENSE)). Upstream development guides: [AGENTS.md](AGENTS.md) and [docs/README.md](docs/README.md).
- Weapon simulator app, importer and sound synthesis: INLEI.
- The pixel art is redrawn from third-party product photos for a personal hobby project. If you hold the rights to one of the source pictures and want it removed, please open an issue.
