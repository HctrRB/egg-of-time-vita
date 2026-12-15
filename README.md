# Egg of Time — PlayStation Vita Port

**[v0.5.1 changes](docs/RELEASE-v0.5.1.md)** · Experimental Fusion Pixel fonts for Chinese, Japanese and Korean.

[v0.5 changes](docs/RELEASE-v0.5.md) · Pixel Perfect 3× gameplay, sharper text and experimental CJK rendering.

**A native, PlayStation Vita–exclusive port of *Chrono Trigger* for Nintendo DS**, based on the upstream
[Egg of Time](https://github.com/power-pudu/egg-of-time) static recompilation by
[Power Pudu](https://github.com/power-pudu).

Egg of Time is not an emulator. It is a **static recompilation**: every function of the game's ARM/Thumb code is
translated into C and compiled natively for the PlayStation Vita's ARMv7 Cortex-A9 + NEON CPU, paired with a
Vita-native runtime (direct `SceGxm` renderer, 16-bit ARM NEON pipeline, 3-core SMP PPU/SPU scheduling, 16 MiB
Clock-paged NitroROM cache, native `SceCtrlData` + right analog stick controls, front touchscreen support, and
LiveArea packaging).

> [!IMPORTANT]
> **You need your own copy of the game.** Egg of Time contains no ROM, no game code, no Steam assets, and no
> copyrighted game art. Because the recompiled game code is statically linked into the PlayStation Vita executable,
> you build your own `.vpk` locally from your own ROM dump — either with the **zero-install Windows Portable Builder**
> (from [hctrrb.github.io/egg-of-time-vita](https://hctrrb.github.io/egg-of-time-vita/) or
> [Releases](https://github.com/HctrRB/egg-of-time-vita/releases)), or from source using
> [VitaSDK](https://vitasdk.org/). See [Playing on PlayStation Vita](#playing-on-playstation-vita)
> and [docs/VITA.md](docs/VITA.md).

## Disclaimers

- This is an unofficial fan project, not affiliated with or endorsed by Square Enix, Nintendo, or Sony Interactive
  Entertainment. *Chrono Trigger* is a trademark of Square Enix.
- **No copyrighted game data is distributed.** You need your own copy of the game. Do not share ROMs, Steam
  `resources.bin` archives, compiled `.vpk`/`.self`/`.elf` binaries containing recompiled game code, or the files
  generated from a ROM (`rom/`, `extract/`, `extract-*/`, `game/`, `build/`, `build-*/`, `dist-vita/`).
- **Upstream origin:** this port is built on top of [power-pudu/egg-of-time](https://github.com/power-pudu/egg-of-time)
  (MIT License). All original reverse-engineering, static recompiler, and Nintendo DS runtime work is credited to
  Power Pudu and contributors; see [Credits & References](#credits--references).
- **AI assistance:** both the upstream project and this PlayStation Vita port were developed with AI coding
  assistance under the direction of their respective maintainers.

## Playing on PlayStation Vita

> [!TIP]
> **Web Hub & Browser Tools:** **[hctrrb.github.io/egg-of-time-vita](https://hctrrb.github.io/egg-of-time-vita/)** —
> 1-click download for the zero-install Portable Builder (`EggOfTime-Vita-Builder-<version>-win64.zip`), client-side `.nds`
> ROM SHA-1 validator, and client-side Steam `resources.bin` translation trimmer (nothing is ever uploaded).

| Title Screen (ES, 960×544) | Millennial Fair (16:9 Widescreen) | Guardia Forest Battle (Classic UI) |
|---|---|---|
| ![Title Screen](web/assets/screenshots/01-title-screen.jpg) | ![Millennial Fair](web/assets/screenshots/02-millennial-fair.jpg) | ![Guardia Forest Battle](web/assets/screenshots/03-guardia-battle.jpg) |

> [!NOTE]
> See **[docs/VITA.md](docs/VITA.md)** for the full PlayStation Vita architecture reference, cross-compilation guide,
> profiling workflow (`eggoftime_perf.log`), and `vita-parse-core` crash debugging instructions.

### Requirements

- A homebrew-enabled PlayStation Vita (HENkaku / Ensō) with VitaShell.
- Your own unmodified Nintendo DS dump of *Chrono Trigger*:

| Version | Game code | Native ROM languages | SHA-1 |
|---|---|---|---|
| Europe (verified) | `YQUP` | English, French | `a6c69d789a6f2e31b27fba950423bea3c2f30a37` |
| USA | `YQUE` | English, French | `11f9e8204e484eab42181b210c9f214584be75bf` |
| Japan | `YQUJ` | Japanese, English | `afc91a3f1f6c1bd02845b76416239e4dabfae19f` |

> [!CAUTION]
> Dump the ROM from your own cartridge. Each `.vpk` build is compiled for the specific region extracted into
> `extract/` (`-DEGG_EXTRACT=<dir>`) and rejects mismatched or modified ROM dumps.

### Quick Start — Portable Builder (Windows x64, Zero Installations)

1. Download **`EggOfTime-Vita-Builder-<version>-win64.zip`** from **[hctrrb.github.io/egg-of-time-vita](https://hctrrb.github.io/egg-of-time-vita/)** or the [Releases page](https://github.com/HctrRB/egg-of-time-vita/releases) and unzip it anywhere. *(Everything is bundled inside: VitaSDK C toolchain, Python 3.12, Capstone, `dsd.exe`, precompiled Vita runtime, and SDL3 3.4.18.)*
2. Double-click **`Build_VPK.bat`** to open the local builder interface in your browser:
   - Choose your clean *Chrono Trigger* (`.nds`) ROM dump.
   - *(Optional, for Spanish and 8 more languages)* Choose the `resources.bin` file from your Steam copy (or the ~2.7 MiB trimmed file from the web tool) to bundle all 9 languages inside the `.vpk`.
   - Click **`Crear eggoftime.vpk`**.
3. Install `eggoftime.vpk` via VitaShell and copy your ROM into folder `ux0:data/eggoftime/` named `CT.nds`.

### Installation & File Layout

1. Install your compiled `eggoftime.vpk` (Title ID `EGGT00001`, extended memory `ATTRIBUTE2=12`) via VitaShell.
2. Copy your unmodified ROM dump to `ux0:data/eggoftime/CT.nds` (or `ux0:data/eggoftime/rom/CT.nds`).
3. Launch **Egg of Time** from the LiveArea.

| What | Path on PlayStation Vita |
|---|---|
| Your ROM dump (required) | `ux0:data/eggoftime/CT.nds` (or `ux0:data/eggoftime/rom/CT.nds`) |
| In-game saves (64 KiB) | `ux0:data/eggoftime/CT.sav` (next to your ROM) |
| Quick save state (when bound in Controls) | `ux0:data/eggoftime/CT.state` (next to your ROM) |
| Settings & remapped controls | `ux0:data/eggoftime/eggoftime.ini`, `ux0:data/eggoftime/controls.ini` |
| Runtime & profiling logs | `ux0:data/eggoftime/eggoftime.log`, `ux0:data/eggoftime/eggoftime_perf.log` |
| Optional runtime switches (`KEY=VALUE`) | `ux0:data/eggoftime/egg_env.txt` |
| Optional Steam text translations archive | `ux0:data/eggoftime/resources.bin` (also checks `steam/resources.bin` or bundled `app0:resources.bin`) |
| Japanese, Korean and Chinese fonts | Included in the VPK. No separate installation needed. |

## Optional Multilingual Text Translations (From Your Steam Copy)

System Settings supports all 9 menu languages out of the box (*System Settings > Menu language*). To also display
in-game dialogue and menus in all 9 languages from the Steam version of *Chrono Trigger* (`de`, `en`, `es`, `fr`,
`it`, `ja`, `ko`, `zh-Hans`, `zh-Hant`), you can either:

1. **Bundle it when creating the VPK:** select your Steam `resources.bin` inside **`Build_VPK.bat`** (or pass
   `-DEGG_VITA_STEAM_RESOURCES=...` when building with CMake), **or**
2. **Add it afterward in your browser (no rebuild needed):** drop your Steam `resources.bin` into the Steam Trimmer at
   **[hctrrb.github.io/egg-of-time-vita/#tools](https://hctrrb.github.io/egg-of-time-vita/#tools)** (or run
   `python3 tools/pack_steam_langs.py "<Steam>/steamapps/common/Chrono Trigger/resources.bin" resources.bin`), then copy
   the resulting ~2.7 MiB **`resources.bin`** file into folder **`ux0:data/eggoftime/`** on your PS Vita (next to
   `CT.nds`).

Then launch the game on PS Vita, press **`SELECT`** → **System Settings → Language**, and choose **`Español (Steam)`**
or any of the 9 languages.

- **Latin accented languages (`es`, `de`, `it`, `fr`):** render out of the box via built-in bitmap glyphs (`¡`, `¿`,
  `ñ`, `á`, `é`, `í`, `ó`, `ú`, `ü`, `ß`, etc.).
- **Japanese, Korean and Chinese (experimental)** use native 10 px Fusion Pixel glyphs for dialogue and 8 px glyphs for small text in v0.5.1. Regional Noto Sans CJK subsets cover missing or ambiguous glyphs. Some characters may still be hard to read.
  Only the selected region loads. The Builder and VPK include the [pixel font licenses](res/vita/fonts/Pixel-Licenses.txt) and [Noto license](res/vita/fonts/OFL.txt).
- **Text translations only — all other mods and Steam media are disabled by design:** cutscenes, music, sound
  effects, extended room edges, HD texture packs, RetroArch shaders, ROM patches, Steam presence/achievements, and
  RetroAchievements are completely removed from this PS Vita port to preserve 60 FPS performance and memory headroom.
  Do not distribute `resources.bin`.

## PlayStation Vita Controls

All controls are native to PlayStation Vita (`SceCtrlData` + Front Touchscreen) and can be remapped individually under
*System Settings > Controls*. Both physical buttons and all **4 Right Analog Stick directions** (`RS UP`, `RS DOWN`,
`RS LEFT`, `RS RIGHT`) are recognized as mappable inputs.

| Nintendo DS / Action | Default PS Vita Binding |
|---|---|
| D-pad | D-pad or Left Analog Stick |
| A / B | Circle / Cross |
| X / Y | Triangle / Square |
| L / R | L / R |
| START / SELECT | START / SELECT |
| Open System Settings | `SELECT` on Title / Game Settings, or while paused (`START`) |
| Touch screen | Front Touchscreen (composed menus, touch System Settings, DS/Touch battle UI) |
| Fast forward (2× speed, hold) | Unbound by default — remappable (e.g., Right Stick direction) |
| Save state / Load state | Unbound by default — remappable (e.g., Right Stick directions) |
| Auto Battle (in battle) | `Triangle` (DS `X`) or tap **AUTO** in DS/Touch battle UI |
| Exit game | Hold `SELECT` for 3 seconds (remappable) |

## Features

### Single-Screen & Widescreen Presentation

- **Single-screen mode (default):** boot logos, title screen, Game Settings, menus, and name entry are composed onto
  the Vita's native `960×544` screen. Two-screen layouts (*Screens stacked* and *Screens side by side*) remain
  available under *System Settings > Screens > Layout*.
- **Widescreen (`16:9` default, `5:3`, `4:3`):** expands the visible field and battle camera without stretching
  sprites or HUDs. *Fill screen sides* optionally tiles narrow room margins.
- **Zoom out (`Off`, `90%`, `85%`, `77%`):** reveals more of the field and world map while optionally preserving
  original text-box size (*Zoomed out text*).
- **Minimap:** overlays the bottom screen's map at the top left in towns, dungeons, and on the world map, with
  configurable size (*Big*, *Medium*, *Small*) and background (*Shadow*, *Parchment*, *Off*).
- **Graphics filter & SNES color:** `Off (Pixel)` (default), 2-pass `Sharp`, or `Smooth` (Bilinear), plus DS original
  or SNES color deepening (*light*, *moderate*, *strong*).

### Gameplay Conveniences

- **System Settings:** organized into 6 Vita-native sections (*Game*, *Screens*, *Picture*, *Sound*, *Cheats*,
  *Controls*), navigable with both physical buttons (`L`/`R` switch sections) and the Front Touchscreen. Saved to
  `ux0:data/eggoftime/eggoftime.ini` and `controls.ini`.
- **Fast forward:** hold your mapped input for 2× speed, with configurable *Fast forward music* (*Sped up* or
  *Normal speed*) and *Fast forward sound* (*All* or *Music only*).
- **Auto Battle:** press `Triangle` (DS `X`) during battle or tap **AUTO** in DS/Touch battle mode to auto-attack at
  2× speed.
- **Quick Save State & Resume:** one quick-save slot (`CT.state`) when bound in Controls, plus automatic resume point
  on clean exit.
- **Cheats:** optional EXP/TP multipliers (`x2`–`x10`), Infinite HP, Infinite MP, and Infinite money.
- **Save Editor:** your 64 KiB `CT.sav` is compatible with
  **[EoT Save Editor](https://github.com/power-pudu/eot-save-editor)**.

### PS Vita Technical Highlights

- **Direct `SceGxm` presenter (`960×544`):** bypasses `SDL_Renderer` with a ~9.25 MiB static CDRAM budget, 0 B
  depth/stencil surface, write-combined CDRAM uploads, and HSR-friendly opaque quads.
- **16-bit ARM NEON & 3-Core SMP pipeline:** unified `U1U5U5U5_ABGR` internal pixel format, NEON `mix_strip`,
  double-buffered PPU snapshots rasterized in 16-row atomic bands across Core 1 and Core 2, dedicated Core 2 SPU
  audio thread, and `rt_halt()` idle sleep on Core 0.
- **16 MiB Clock-paged NitroROM cache:** streams the 128 MiB ROM in 256 × 64 KiB pages inside `USER_RW` memory,
  paired with 10 verified NitroSDK `MI_*`/LZ77 HLE routines and coalesced SPI save writes (350 ms debounce).
- **Native Front Touch:** direct `<psp2/touch.h>` polling across composed menus, System Settings, and DS/Touch battle
  UI without any virtual pad overlay.

### Known Issues

- **Extras (`ov009`) temporarily disabled:** selecting **Extras** from the Title screen is currently intercepted and
  returns cleanly to the Title menu with a localized notice while real-hardware freezes in Extras sub-scenes
  (Theater, Gallery, Music, Dojo, Item, Endings, Atlas) are diagnosed and fixed.

## Building from Source (Developers / Linux / macOS)

### Prerequisites

- **[VitaSDK](https://vitasdk.org/)** (`VITASDK` environment variable set: `arm-vita-eabi-gcc`, `vita-mksfoex`,
  `vita-pack-vpk`, `vita-parse-core`).
- **CMake 3.25+** and **Ninja**.
- **Python 3** with **Capstone** (`pip install capstone`).
- **[ds-decomp (`dsd`) v0.12.1](https://github.com/AetiasHax/ds-decomp/releases)** in `tools/dsd/` or on `PATH`.
- Your own unmodified *Chrono Trigger* (Nintendo DS) ROM dump.

### Steps

1. **Extract your ROM** (never commit the extracted directory):

   ```sh
   dsd rom extract --rom path/to/CT.nds --output-path extract-eu
   ```

2. **Configure and build with the VitaSDK toolchain** (SDL3 3.4.18 is fetched and compiled statically with only Audio,
   Joystick, and Events enabled):

   ```sh
   cmake -S . -B build-vita -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
     -DEGG_EXTRACT=extract-eu
   cmake --build build-vita
   ```

   Optional CMake flags:
   - `-DEGG_VITA_STEAM_RESOURCES=path/to/trimmed/resources.bin` — bundles your own trimmed text-only `resources.bin`
     into `app0:resources.bin` for personal use (never distribute the resulting `.vpk`).
   - `-DEGG_VITA_STACK_USAGE=ON` — emits GCC `.su` stack-usage reports.

3. **Install & deploy:** install `build-vita/eggoftime.vpk` on your PS Vita via VitaShell and copy your ROM to
   `ux0:data/eggoftime/CT.nds`. Keep `build-vita/eggoftime.elf` and `build-vita/eggoftime.map` locally for
   `vita-parse-core` crash analysis.

For architecture details, profiling (`eggoftime_perf.log`), and crash debugging, see **[docs/VITA.md](docs/VITA.md)**.

## License

Egg of Time's source code is MIT-licensed; the game itself is not covered, and third-party components keep their own
licenses. See [LICENSE.md](LICENSE.md).

## Credits & References

- **[Egg of Time (upstream)](https://github.com/power-pudu/egg-of-time)** by **Power Pudu** — original static
  recompiler, Nintendo DS runtime, widescreen/single-screen presentation, UI, and documentation ([DESIGN.md](DESIGN.md),
  [NOTES.md](NOTES.md)).
- **[VitaSDK](https://github.com/vitasdk)** — PlayStation Vita cross-compilation toolchain, CMake macros, and SCE
  system stub libraries.
- **[SDL3](https://libsdl.org)** (zlib License) — audio/events layer and precompiled `SceGxm` `.gxp` shader bytecode
  derived from `src/render/vitagxm/SDL_render_vita_gxm_shaders.h` (Copyright (C) 1997-2026 Sam Lantinga
  `<slouken@libsdl.org>`, zlib License) embedded in `runtime/vita_gxm.c`.
- **[ds-decomp](https://github.com/AetiasHax/ds-decomp)** and **[dsd-ghidra](https://github.com/AetiasHax/dsd-ghidra)**
  by AetiasHax; **[Capstone](https://www.capstone-engine.org)**.
- **[minicoro](https://github.com/edubart/minicoro)** (MIT) and **[stb_truetype](https://github.com/nothings/stb)**
  (MIT / Public Domain, used for optional fallback fonts in multilingual text rendering).
- **PixelMplus10** (M+ FONTS PROJECT) for Japanese UI glyphs (`runtime/ui_font_ja.inc`) and **Fusion Pixel Font 10px**
  (TakWolf, SIL OFL 1.1) for Korean and Chinese UI glyphs (`runtime/ui_font_cjk.inc`).
- Hardware details from **[GBATEK](https://problemkaputt.de/gbatek.htm)** and VitaSDK `psp2` headers.
