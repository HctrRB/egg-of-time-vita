# Egg of Time (PlayStation Vita Port)

**A native PlayStation Vita and PC port of *Chrono Trigger* for Nintendo DS**, based on the upstream [Egg of Time](https://github.com/power-pudu/egg-of-time) static recompilation by [Power Pudu](https://github.com/power-pudu).

Egg of Time is not an emulator. It is a **static recompilation**: every function of the game's code is translated
into C and compiled into a native program, with a small runtime standing in for the DS hardware. This repository
extends Egg of Time with a native **PlayStation Vita** port (direct `SceGxm` renderer, 16-bit ARM NEON pipeline,
3-core SMP PPU/SPU scheduling, Clock-paged NitroROM cache, native front touchscreen, and LiveArea packaging) while
preserving desktop (Windows, Linux, macOS) support and save compatibility.

> [!IMPORTANT]
> **You need your own copy of the game.** Egg of Time contains no ROM, no game code, no Steam assets, and no
> copyrighted game art. On PlayStation Vita, because the recompiled game code is statically linked into the
> executable, you must build your own `.vpk` from your own ROM dump using [VitaSDK](https://vitasdk.org/). See
> [Playing on PlayStation Vita](#playing-on-playstation-vita) and [docs/VITA.md](docs/VITA.md).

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

> [!NOTE]
> See **[docs/VITA.md](docs/VITA.md)** for the full PlayStation Vita architecture reference, cross-compilation guide,
> profiling workflow (`eggoftime_perf.log`), and `vita-parse-core` crash debugging instructions.

### Requirements

- A homebrew-enabled PlayStation Vita (HENkaku / Ensō) with VitaShell.
- Your own unmodified Nintendo DS dump of *Chrono Trigger* (the Vita port is verified with the European `YQUP` ROM,
  128 MiB, SHA-1 `a6c69d789a6f2e31b27fba950423bea3c2f30a37`; USA `YQUE` and Japan `YQUJ` can also be built by
  extracting that region and passing `-DEGG_EXTRACT=<dir>`).
- A `.vpk` built from source with VitaSDK (see [Building for PlayStation Vita](#building-for-playstation-vita)).

### Installation & File Layout

1. Install your compiled `eggoftime.vpk` (Title ID `EGGT00001`, extended memory `ATTRIBUTE2=12`) via VitaShell.
2. Copy your unmodified ROM dump to `ux0:data/eggoftime/CT.nds` (or `ux0:data/eggoftime/rom/CT.nds`).
3. Launch **Egg of Time** from the LiveArea.

| What | Path on PlayStation Vita |
|---|---|
| Your ROM dump (required) | `ux0:data/eggoftime/CT.nds` (or `ux0:data/eggoftime/rom/CT.nds`) |
| In-game saves (64 KiB, PC-compatible) | `ux0:data/eggoftime/CT.sav` (next to your ROM) |
| Save state (if bound in Controls) | `ux0:data/eggoftime/CT.state` (next to your ROM) |
| Settings & remapped controls | `ux0:data/eggoftime/eggoftime.ini`, `ux0:data/eggoftime/controls.ini` |
| Runtime & profiling logs | `ux0:data/eggoftime/eggoftime.log`, `ux0:data/eggoftime/eggoftime_perf.log` |
| Optional runtime switches (`KEY=VALUE`) | `ux0:data/eggoftime/egg_env.txt` |
| Optional Steam translations archive | `ux0:data/eggoftime/resources.bin` (also checks `steam/resources.bin`) |
| Optional CJK fallback font (`ja`/`ko`/`zh`) | `ux0:data/eggoftime/fonts/NotoSansCJK-Regular.ttc` |

### Optional Multilingual Translations on Vita (From Your Steam Copy)

System Settings supports all 9 UI languages out of the box (*System Settings > Menu language*). To also display
in-game dialogue and menus in all 9 Steam languages (`de`, `en`, `es`, `fr`, `it`, `ja`, `ko`, `zh-Hans`, `zh-Hant`),
extract the localization text from your own Steam installation of *Chrono Trigger* using `tools/pack_steam_langs.py`:

```sh
python3 tools/pack_steam_langs.py "<Steam>/steamapps/common/Chrono Trigger/resources.bin" resources.bin
```

Copy the resulting compact (~2.7 MiB) `resources.bin` to `ux0:data/eggoftime/resources.bin` and select the desired
`<Language> (Steam)` entry under *System Settings > Language*. For Japanese, Korean, and Chinese, also place
`NotoSansCJK-Regular.ttc` in `ux0:data/eggoftime/fonts/`. Do not distribute `resources.bin`.

### PlayStation Vita Controls

Buttons are mapped by Nintendo DS physical position and can be remapped under *System Settings > Controls*:

| Nintendo DS / Action | PlayStation Vita |
|---|---|
| D-pad | D-pad or Left Analog Stick |
| A / B | Circle / Cross |
| X / Y | Triangle / Square |
| L / R | L / R triggers |
| START / SELECT | START / SELECT |
| Open System Settings | SELECT on Title / Game Settings, or while paused (START) |
| Touch screen | Front Touchscreen (composed menus, touch System Settings, DS/Touch battle UI) |
| Fast forward / Save state / Load state | Unbound by default (remappable under *System Settings > Controls*) |
| Exit game | Hold SELECT for 3 seconds (remappable) |

### PlayStation Vita Port Highlights & Differences

- **Direct `SceGxm` presenter (`960x544`):** bypasses `SDL_Renderer` with a ~9.25 MiB static CDRAM budget, 0 B
  depth/stencil surface, write-combined CDRAM uploads, opaque HSR-friendly main quad, and `Pixel`, 2-pass `Sharp`,
  and `Smooth` (Bilinear) filters.
- **16-bit ARM NEON & 3-Core SMP pipeline:** unified `U1U5U5U5_ABGR` internal pixel format, NEON `mix_strip`,
  double-buffered PPU snapshots rasterized in 16-row atomic bands across Core 1 and Core 2, dedicated Core 2 SPU
  audio thread, and `rt_halt()` sleep on Core 0.
- **16 MiB Clock-paged NitroROM cache:** streams the 128 MiB ROM in 256 x 64 KiB pages inside `USER_RW` memory,
  paired with 10 verified NitroSDK `MI_*`/LZ77 HLE routines and coalesced SPI save writes (350 ms debounce).
- **Native front touch without virtual pad:** single-screen touch works across composed game menus, touch System
  Settings, and selectable DS/Touch battle UI, while the phone virtual pad stays disabled.
- **Desktop-only features excluded on Vita:** FFmpeg cutscene/music/sound mods (`EGG_MEDIA=OFF`), Slang shaders,
  RetroAchievements (`EGG_RETROACHIEVEMENTS=OFF`), local achievements launcher bridge, Steam PC presence/edges, and
  second monitor window.

### Known Issues (PlayStation Vita)

- **Extras (`ov009`) temporarily disabled:** selecting **Extras** from the Title screen is currently intercepted on
  PS Vita and returns cleanly to the Title menu with a localized notice while real-hardware freezes in Extras
  sub-scenes (Theater, Gallery, Music, Dojo, Item, Endings, Atlas) are diagnosed and fixed. Desktop builds are
  unaffected.

## Save Editor

To edit your in-game saves (`rom\CT.sav`), use **[EoT Save Editor](https://github.com/power-pudu/eot-save-editor)**.

## Playing on Windows

> [!WARNING]
> **Windows may block the first launch** with a blue or red "Windows protected your PC" screen. Egg of Time is
> not signed with a paid certificate, so Windows SmartScreen doesn't recognise it yet. Click **More info**, then
> **Run anyway**. Windows remembers your choice for this version.

1. Download the latest `EggOfTime-<version>-windows-x64.zip` from the
   [Releases page](https://github.com/power-pudu/egg-of-time/releases).
2. Unzip it into a folder you can write to, such as `Documents\Egg of Time`. Avoid `Program Files`.
3. Start **`Egg of Time.exe`** and choose your ROM (a `.nds` file) when asked.
4. Wait for the first-start build. Egg of Time translates the game from your ROM into native code. This
   takes a few minutes and shows a progress bar. Later starts take about two seconds.

> [!NOTE]
> Nothing is installed and nothing is downloaded: the tools the build uses (dsd, Python, clang) come in the zip's
> `kit\` folder. If the build fails, `game\build.log` has the details.

**Where your files are.** Everything stays in the Egg of Time folder:

| What | Where |
|---|---|
| Your ROM (copied there on first start) | `rom\CT.nds` |
| In-game saves | `rom\CT.sav` |
| Save state (F5 / F7) | `rom\CT.state` |
| Settings | `eggoftime.ini`, `controls.ini` |
| Mods | `mods\cutscenes\`, `mods\music\`, `mods\translation\` |

> [!TIP]
> **Updating:** unzip the new version over the old folder. Your ROM, saves and settings are kept. If the new
> version changed the recompiler, the game is built again on its first start.

## Playing on Linux

1. Install Python 3 if you don't have it (SteamOS and most distros do). The first-start build uses your
   system's `python3` and the C compiler bundled in the download (Zig), so no compiler or development headers
   are needed:
   - Debian/Ubuntu: `sudo apt install python3`
   - Fedora: `sudo dnf install python3`
   - Arch: `sudo pacman -S python`
2. Download the latest release from the [Releases page](https://github.com/power-pudu/egg-of-time/releases), either:
   - `EggOfTime-<version>-x86_64.AppImage`: make it executable (`chmod +x EggOfTime-*.AppImage`) and start it.
     The AppImage is read-only, so your ROM, game build, saves, settings and mods go in
     `~/.local/share/EggOfTime/` (or `$XDG_DATA_HOME/EggOfTime/`) instead of next to it.
   - `EggOfTime-<version>-linux-x64.tar.gz`: extract it (`tar xzf EggOfTime-*-linux-x64.tar.gz`) and start
     `Egg of Time` in the extracted folder. Your files go in the same places as on Windows, with `/`.
3. Choose your ROM, or pass it: `"./Egg of Time" path/to/rom.nds` (or `./EggOfTime-*.AppImage path/to/rom.nds`).
4. Wait for the first-start build (about two minutes), as on Windows.

> [!NOTE]
> The download runs on x86-64 distros with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 and later).
> The file dialog needs xdg-desktop-portal or zenity. On other systems, build from source (see
> [Building from source](#building-from-source)).

## Playing on macOS

Apple Silicon Macs, macOS 13 or newer. Tested on a real Mac: the first-start build and the game work.

1. Download the latest `EggOfTime-<version>-macos-arm64.zip` from the
   [Releases page](https://github.com/power-pudu/egg-of-time/releases), extract it and move `Egg of Time.app`
   to Applications. It bundles everything the first-start build needs (dsd, Zig, Python).
2. The app is not notarized by Apple, so clear the download's quarantine once:
   `xattr -cr "/Applications/Egg of Time.app"` (or allow it under System Settings > Privacy & Security).
3. Open it and choose your ROM, then wait for the first-start build, as on Windows.

> [!NOTE]
> The very first time you open the app, macOS may say that Egg of Time is not responding and could not be
> started. Wait: macOS is checking every file of the app (it is not notarized), and the app starts once that
> is done. Later starts are quick.

Your ROM, game build, saves, settings and mods go in `~/Library/Application Support/EggOfTime/`. The Steam
release is for Windows only, so the Connect Steam version page is not shown on macOS.

## Your ROM

Egg of Time builds the game from your dump of *Chrono Trigger* for Nintendo DS, in any of these versions:

| Version | Game code | Languages | SHA-1 |
| --- | --- | --- | --- |
| USA | `YQUE` | English, French | `11f9e8204e484eab42181b210c9f214584be75bf` |
| Europe | `YQUP` | English, French | `a6c69d789a6f2e31b27fba950423bea3c2f30a37` |
| Japan | `YQUJ` | Japanese, English | `afc91a3f1f6c1bd02845b76416239e4dabfae19f` |

The game is built for the version you choose. To change version, delete `rom\CT.nds` (or start the game with
another ROM as its argument): the game is built again. `rom\CT.sav` stays, so keep a copy of it if you go back and
forth. RetroAchievements only knows the versions the achievement set lists.

> [!CAUTION]
> Dump it from your own cartridge. The release refuses any other file (modified ROMs, other dumps). A source build
> is made for the version in `extract/`, and refuses a ROM of another version.

## Features

### Made for one screen

The DS shows the game on two screens. Egg of Time shows it on one by default:

- The boot logos, title screen, Game Settings and name entry are laid out on a single screen. Any button
  starts the game from the title screen.
- New games use the game's own Classic battle mode, the one-screen layout of the original SNES game.
- The two-screen layouts are still there (F2, or System Settings > Layout): stacked, side by side, or swapped (F3).
- **Second monitor**: System Settings > Second screen window shows the other DS screen in a window of its own.
- **Minimap**: System Settings > Minimap shows the bottom screen's map at the top left of the one screen, in
  towns, dungeons and on the world map; hidden in battles and while a text box would be under it. Minimap size
  makes it big, medium or small; Minimap background adds the parchment, or a
  translucent black rounded square (Shadow), behind the map.
  Drag it to your second monitor: it goes fullscreen there with the Window mode setting, and opens there again
  next time. The game then shows both DS screens as the DS does, without the one-screen layouts: the main
  window shows the top screen (widescreen in the field with the Aspect ratio setting), the second window the
  bottom one, and F3 swaps them.
  You can touch the bottom screen with the mouse in either window. Shaders apply to the main window only.

### Graphics

- **Widescreen**: 16:9 by default, also 5:3, 21:9 or the window's own shape. You see more of the world while
  exploring and in battle, with nothing stretched. Menus and text boxes stay in the centred 4:3 area.
  Rooms narrower than the screen show black at their sides, as in the original; System Settings > Fill screen
  sides fills them with the room's tiles instead. With it off, the view also stops at the ends of the room.
  If you own the game on Steam, rooms show the tiles the Steam release draws beside them (System Settings > Connect
  Steam version > Import extended maps). They are read from your Steam copy when the game starts; nothing is copied
  or saved. A copy in an unusual place can be picked on that page, or named with the `EGG_STEAM_DIR` environment
  variable.
- **Steam** (Windows, with your Steam copy connected and Steam running): Steam shows you playing Chrono Trigger
  while Egg of Time runs, and each ending you see unlocks its Steam achievement (Trigger Steam achievements).
  Endings your save had already seen unlock too, once it loads.
- **Steam cutscenes** (with your Steam copy connected): System Settings > Connect Steam version > Override
  cutscenes plays the Steam release's HD cutscenes in place of the DS movies it has (all but two), read from your
  copy as they play; nothing is copied or saved. Your own cutscene mods (`mods\cutscenes\`) still come first.
- **Steam music** (with your Steam copy connected): System Settings > Connect Steam version > Override music plays
  the Steam release's version of each music track it has (all but the DS-only ones), read from your copy into
  memory; nothing is copied or saved. Your own music mods (`mods\music\`) still come first.
- **Steam sound effects** (with your Steam copy connected): System Settings > Connect Steam version > Override sounds
  plays the Steam release's version of each sound effect it has (417 of the 512), read from your copy into memory and
  each brought to the loudness the DS plays it at; nothing is copied or saved. Your own effect files and sample files (`mods\sounds\`) still come first.
- **Steam translations** (with your Steam copy connected): System Settings > Connect Steam version > Use Steam
  translation shows the game's text in a language of the Steam release (Translation language), Chinese, Japanese and
  Korean included. System Settings > Language lists them too, after the game's own languages, as "<language>
  (Steam)", and System Settings itself is in that language. It changes at once, in game: text already on
  screen keeps its language until the game draws it again (a menu reopened, the next scene). Only the game's own
  languages (English, French, Japanese) still need a restart. Nothing is copied or saved. Letters the game's font lacks are drawn from a font mod's font file when it has them, else from
  your system's fonts (on Linux, install Noto Sans CJK for Chinese, Japanese and Korean). A few lines the Steam
  release writes with its own button prompts keep the game's text, and so does a file a translation patch changed.
- **Zoom out** (System Settings; Off by default, 85% or 77%, which is 80% above 60 fps): shows more of the world while exploring, in battle and
  on the world map, in single screen mode. Text boxes and battle menus keep their size and place. Very wide aspect
  ratios zoom out less. Pixel art looks best with a high internal resolution or the Sharp filter.
- **Resolution**: 1x (256Ã—192) up to 11x (2816Ã—2112), or Auto.
- **Framerate**: 30 to 144 fps or unlimited. Above 60 fps, scrolling is smoothed: the camera glides between the
  game's frames. The game itself still runs at 60, so timing, animation, sound and input are unchanged.
- **Filters**: Pixel, Sharp (default), Smooth, or LCD (the DS screen's pixel grid).
- **Colour**: the DS version's colours look washed out on a PC screen. The SNES settings (light, the default;
  moderate; strong) bring them closer to the SNES look. Original keeps the DS colours.
- **Window**: windowed, borderless (default) or fullscreen; V-Sync on or off.

### Mods

- **Cutscenes**: put an MP4 video (H.264 or H.265, up to 4K) in `mods\cutscenes\` to replace one of the anime
  cutscenes, for example `op_ds.mp4` for the opening. The `readme.txt` there lists the file names.
- **Music**: put an audio file in `mods\music\` to replace a music track, for example `BGM_18.ogg` for
  "Chrono Trigger". Use OGG, Opus, FLAC, MP3, WAV or M4A, looped with `LOOPSTART`/`LOOPEND` tags, or MSU-1
  `.pcm` files. The `readme.txt` there lists every track with its Music Box title.
- **Sounds**: put an audio file in `mods\sounds\` to replace a sound effect, for example `SE_0A3.wav`, or in a
  wave archive's folder to replace one of the instruments' samples wherever it plays, for example
  `WAVE_SE_01.wav` (the game still plays its notes on it). The same formats as music. System Settings >
  Dump audio saves every effect and sample as WAV files in `mods\sounds\dump`, under these names. The
  `readme.txt` there has the details.
- **Translations**: put a translation patch in `mods\translation\`: IPS (`.ips`), BPS (`.bps`), xdelta
  (`.xdelta`, `.vcdiff`, `.xdelta3`) or xdelta 1 (`.delta`). It is applied to your ROM when the game is built,
  so `rom\CT.nds` stays the unmodified dump. Patches apply in file-name order, so a translation split into
  several files works, and so does a base patch followed by a fix. A translation made for another version
  works on a USA or European game too: put your dump of that version next to it (`.nds`), and its text, fonts and
  graphics are carried over. The Japanese game takes only patches made for it. The `readme.txt` there has the details. Changing a patch rebuilds
  the game on the next start.
- Cutscene, music and sound mods can be turned off in System Settings > Mods.

### System Settings

Open it with **SELECT** on the title menu or the Game Settings screen, or while the game is paused (START). Close
it with B or SELECT. Changes apply immediately and are saved in `eggoftime.ini`. Language (English or French on the USA
and European games, Japanese or English on the Japanese one, then the Steam release's languages with your Steam copy
connected) also sets the language of this menu, at once; the game
needs a restart for it: the menu asks whether to restart now (unsaved progress is lost) or keep the change for the
next start.

**Controls** remaps the buttons: each DS button, fast forward, Save state, Load state and Exit game has a keyboard key and
a gamepad button. Left/Right pick the column, A waits for the new key or button (Escape cancels). Choosing one that
another button already uses swaps the two. Save state and Load state start empty and only ever get what you give
them: an empty slot refuses a key or button that a DS button or fast forward uses, and one taken from a slot leaves
it empty. Exit game quits when held for 3 seconds, so it can share a key or button with anything. The last row,
Reset to defaults, restores the table below and empties the slots. The mapping is saved in
`controls.ini`.

### RetroAchievements

Egg of Time supports [RetroAchievements](https://retroachievements.org): unlocks pop up in the window as
you play, and your profile shows what you are doing. Log in under System Settings > **Achievements**: A on Name
or Password types it with the keyboard (Enter when done), then Log in. Without a keyboard, write

```ini
username = <your name>
password = <your password>
```

into `retroachievements.ini`, beside `eggoftime.ini`: the next start logs in and replaces the password with a login token.
Only the token is ever saved. Achievements count as softcore (save states and fast forward stay usable). Your ROM
must be a dump the set knows; Egg of Time identifies it the way RetroAchievements' emulators do.

### Egg of Time achievements

While you are not logged in to RetroAchievements, Egg of Time keeps 31 achievements of its own, on this computer
only: story milestones, the main side quests, the Black Omen and the 13 endings. They pop up like
RetroAchievements' unlocks, with badges drawn from the game's own art. Loading a save that is already further
along unlocks what it has done at once, in one summary popup. System Settings > **Achievements** lists them
while logged out; its Reset row forgets them all (A asks again first). They are kept in `local_achievements.ini`,
beside `eggoftime.ini`. Logged in, only RetroAchievements counts, so a scene never shows two popups.

### Fast forward

Hold **Left Shift** (or the gamepad's right trigger; remappable under Controls) to run the game at 2x speed. System Settings > Fast forward
music picks how the music sounds meanwhile: Sped up (the default) plays it faster and higher, as emulators do;
Normal speed keeps it at its own tempo and pitch. With Normal speed the music falls behind the game, so anything
that waits for a piece of music to end (a fanfare, say) still takes its usual time. Fast forward sound at Music only
mutes everything but the music while fast forwarding, sparing you the sped-up sound effects.

### Auto Battle

As in the Steam release, press **X** (the S key, or the gamepad's north button) in a battle to turn Auto Battle on or
off; on a phone, in a DS-mode battle, tap the **AUTO** button above the party's HP/MP panels (framed in teal while it
is on; Classic battles use the virtual pad's X). While it is on, every party member whose turn comes attacks, at the
target the game picks first, and the battle runs at 2x speed. It only ever uses Attack: a tech or item list left open
is closed. It stays on from battle to battle until it is turned off, and works in both Game Modes (Classic and DS).

### Save states

**F5** saves and **F7** loads, plus any key or gamepad button you assign under System Settings > Controls (none by
default; F5 and F7 keep working). There is one slot, `rom\CT.state`, next to your in-game saves. States keep working
after updates and move between Windows and Linux.

## Controls

Gamepads work out of the box. The DS face buttons map by position: A is the right button, B the bottom one.
The defaults below can be changed in System Settings > Controls.

| DS | Keyboard | Gamepad |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| A / B | X / Z | East / South button |
| X / Y | S / A | North / West button |
| L / R | Q / W | Shoulder buttons |
| START / SELECT | Enter / Backspace | Start / Back |
| Touch screen | Mouse, when the bottom screen is shown | â€” |
| Fast forward (hold) | Left Shift | Right trigger |
| Exit game (hold 3 seconds) | Esc | Back |

| Key | Action |
|---|---|
| F1 | System Settings, anywhere (the game keeps running) |
| F2 | Layout: top screen only / stacked / side by side |
| F3 | Swap the screens |
| F4 | Filter |
| F11 | Windowed / fullscreen |
| F5 / F7 | Save / load state |

## Status

- Fully playable: a complete run from the opening to the ending has been played. Battles, sound, music and
  cutscenes work. Some minor issues may remain.
- Windows (clang) and Linux (gcc) are tested. macOS compiles but is untested.
- Not implemented: Wi-Fi, the microphone, and the 3D engine's textures, lighting and effects (the game's only 3D
  seen so far, the needle of the Epoch's ring of ages, uses none).

> [!TIP]
> Found a bug? Open an issue. A save state (`rom\CT.state`) taken just before the bug helps a lot.

## How it works

The release contains a runtime (the DS hardware, written for this project) and a toolkit, but none of the game.
On the first start:

1. [ds-decomp](https://github.com/AetiasHax/ds-decomp) extracts the game's code from your ROM.
2. The recompiler (`tools/recomp/`) translates each of the game's ~9,000 ARM and Thumb functions into one C
   function.
3. clang compiles them into the game library, `game\eggoftime_game.dll`, which the runtime loads.

The runtime provides what the code expects from a DS:

- both 2D graphics engines;
- the sound driver, reimplemented so the game's own music and sound data play;
- threads, interrupts, saves, touch and the clock.

The game's anime cutscenes play through its own recompiled decoder.

[DESIGN.md](DESIGN.md) explains the architecture and the problems solved along the way.

## Building from source

For development, or to play on Linux and macOS.

### Requirements

- CMake 3.25 or newer, and Ninja.
- A C11 compiler: clang (llvm-mingw on Windows) or gcc.
- Python 3 with Capstone (`pip install capstone`).
- SDL3:
  - Windows: the SDL3 development zip.
  - macOS: `brew install sdl3`.
  - Linux: your distro's package if it has one. Otherwise CMake builds SDL 3.4.18 from source; install the
    X11/Wayland and ALSA/PulseAudio development packages first.
- FFmpeg (libavformat, libavcodec, libavutil, libswscale, libswresample), for movie and music mods:
  - Windows: a shared build such as `ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip` from
    [BtbN/FFmpeg-Builds](https://github.com/BtbN/FFmpeg-Builds/releases). The build copies its DLLs next to the
    executable.
  - macOS: `brew install ffmpeg`.
  - Linux (Debian/Ubuntu): `libavformat-dev libavcodec-dev libswscale-dev libswresample-dev`.
- libcurl, for RetroAchievements:
  - Windows: `curl-*-win64-mingw.zip` from [curl.se/windows](https://curl.se/windows/), added to
    `CMAKE_PREFIX_PATH`. The build copies its DLL next to the executable.
  - macOS: the system's.
  - Linux (Debian/Ubuntu): `libcurl4-openssl-dev`.

  [rcheevos](https://github.com/RetroAchievements/rcheevos) is downloaded and built by CMake.
- [ds-decomp (dsd) v0.12.1](https://github.com/AetiasHax/ds-decomp/releases), in `tools/dsd/` or on your `PATH`.
- [xdelta3](https://github.com/jmacd/xdelta) only to bundle it in a release: `scripts/package.py --xdelta`
  puts it in `kit/xdelta3/` (the release workflow does).

### Steps

1. **Add your ROM** as `rom/CT.nds` (see [Your ROM](#your-rom)).
2. **Extract it.** This creates `extract/`, which the recompiler reads. It holds game data: it stays on your
   machine, **never commit it**.

   ```sh
   dsd rom extract --rom rom/CT.nds --output-path extract
   ```

3. **Build.** The build generates the C code from `extract/` and `config/` (the dsd analysis, included in this
   repository), then compiles it. The first build takes a few minutes.
   - Linux / macOS: `scripts/build.sh` (output in `build/`).
   - Windows (llvm-mingw, SDL3 zip, FFmpeg and curl builds):

     ```sh
     cmake -S . -B build -G Ninja -DCMAKE_C_COMPILER=clang "-DCMAKE_PREFIX_PATH=<SDL3>/x86_64-w64-mingw32;<FFmpeg>;<curl>"
     cmake --build build
     ```

   For the European or Japanese game, extract its ROM to a folder of its own and add `-DEGG_EXTRACT=<folder>`.

4. **Run.** Copy your ROM to `build/rom/CT.nds`. Then run `Egg of Time` (`Egg of Time.exe` on Windows) from
   `build/`. You can also pass a ROM path: `"Egg of Time" path/to/rom.nds`. Saves go next to the ROM.

### Build options

- `-DEGG_SINGLE_SCREEN=OFF` keeps the DS's two-screen presentation and defaults, for devices with two screens.
- `-DEGG_RUNTIME_ONLY=ON` builds only the runtime, without the game, which needs no ROM. CI and the release
  use it.

### Building for PlayStation Vita

Requires [VitaSDK](https://vitasdk.org/) (`VITASDK` environment variable set), CMake 3.25+, Ninja, Python 3 with
Capstone (`pip install capstone`), and `dsd` v0.12.1.

1. Extract your unmodified ROM dump (for example, European `YQUP`):

   ```sh
   dsd rom extract --rom path/to/CT.nds --output-path extract-eu
   ```

2. Configure and build with the VitaSDK toolchain (SDL3 3.4.18 is fetched and compiled statically with only Audio,
   Joystick, and Events enabled):

   ```sh
   cmake -S . -B build-vita -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
     -DEGG_EXTRACT=extract-eu
   cmake --build build-vita
   ```

3. Install `build-vita/eggoftime.vpk` onto your PS Vita and place your ROM at `ux0:data/eggoftime/CT.nds`. Keep
   `build-vita/eggoftime.elf` and `build-vita/eggoftime.map` locally for `vita-parse-core` crash analysis.

For full build options (`-DEGG_VITA_STACK_USAGE=ON`, `-DEGG_VITA_STEAM_RESOURCES=...`), architecture details,
profiling, and debugging, see **[docs/VITA.md](docs/VITA.md)**.

### Making a release

Pushing a `v*` tag runs `.github/workflows/release.yml`. It builds the runtime for Windows and Linux, packages
each with the toolkit (`scripts/package.py`) and publishes the Windows zip and the Linux tar.gz. The packager refuses ROMs, extracted files and generated code.

## License

Egg of Time's source code is MIT-licensed; the game itself is not covered, and third-party components keep
their own licenses. See [LICENSE.md](LICENSE.md).

## Credits & References

- **[Egg of Time (upstream)](https://github.com/power-pudu/egg-of-time)** by **Power Pudu** — original static
  recompiler, Nintendo DS runtime, widescreen/single-screen presentation, UI, and documentation, on which this
  PlayStation Vita port is built.
- **[VitaSDK](https://github.com/vitasdk)** — PlayStation Vita cross-compilation toolchain, CMake macros, and SCE
  system stub libraries.
- **[SDL3](https://libsdl.org)** (zlib License) — platform audio/input/events layer, and precompiled `SceGxm` `.gxp`
  shader bytecode derived from `src/render/vitagxm/SDL_render_vita_gxm_shaders.h`
  (Copyright (C) 1997-2026 Sam Lantinga `<slouken@libsdl.org>`, zlib License) embedded in `runtime/vita_gxm.c`.
- [ds-decomp](https://github.com/AetiasHax/ds-decomp) and [dsd-ghidra](https://github.com/AetiasHax/dsd-ghidra)
  by AetiasHax, for the analysis the recompiler builds on.
- [FFmpeg](https://ffmpeg.org) (LGPL, linked dynamically on desktop),
  [rcheevos](https://github.com/RetroAchievements/rcheevos) (MIT) and [curl](https://curl.se) for RetroAchievements
  (desktop),
  [minicoro](https://github.com/edubart/minicoro) and [stb_truetype](https://github.com/nothings/stb) (font mods /
  fallback fonts, bundled in `runtime/third_party/`, under their own licenses),
  [xdelta3](https://github.com/jmacd/xdelta) (Apache 2.0, bundled in desktop release kits for xdelta translation
  patches), [Capstone](https://www.capstone-engine.org), and [llvm-mingw](https://github.com/mstorsjo/llvm-mingw)
  and Python in the Windows release.
- PixelMplus10 (M+ FONTS PROJECT) for Japanese UI glyphs (`runtime/ui_font_ja.inc`) and Fusion Pixel Font 10px
  (TakWolf, SIL OFL 1.1) for Korean and Chinese UI glyphs (`runtime/ui_font_cjk.inc`).
- Hardware details from [GBATEK](https://problemkaputt.de/gbatek.htm) and VitaSDK/PSP2 headers.
- The desktop LCD filter is based on the [lcd3x shader](https://github.com/libretro/slang-shaders/blob/master/handheld/shaders/lcd3x.slang)
  by Gigaherz (public domain).
