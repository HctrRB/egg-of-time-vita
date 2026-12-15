# PlayStation Vita Port — Architecture, Build & Reference Guide

This document covers the technical architecture, cross-compilation workflow, runtime configuration, profiling,
debugging, and third-party references for the **PlayStation Vita–exclusive** port of **Egg of Time** (based on
[power-pudu/egg-of-time](https://github.com/power-pudu/egg-of-time)).

---

## 1. Target Hardware & Packaging

| Property | Value |
|---|---|
| Target SoC / GPU | PlayStation Vita — ARMv7 Cortex-A9 (3 user cores, NEON) + PowerVR SGX543MP4+ (TBDR) |
| Native Display | `960×544` (`A8B8G8R8` triple-buffered display surfaces) |
| Title ID / Version | `EGGT00001` / `01.00` |
| Extended Memory | `VITA_MKSFOEX_FLAGS="-d ATTRIBUTE2=12"` |
| Clock Requests (`vita_prof.c`) | ARM `444 MHz`, Bus `222 MHz`, GPU `222 MHz`, GPU Xbar `166 MHz` |
| Verified ROM | *Chrono Trigger (Europe) (En,Fr)* (`YQUP`, `134,217,728` bytes, SHA-1 `a6c69d789a6f2e31b27fba950423bea3c2f30a37`) |
| Save Format | Standard 64 KiB DS backup RAM (`CT.sav`) and `.state` quick-save slot (`CT.state`) |

> [!CAUTION]
> On PlayStation Vita, the recompiled game code (`egg_vita_game`) is statically linked into `eggoftime.self` inside
> `eggoftime.vpk`. **Never distribute compiled `.vpk`, `.self`, `.elf`, extracted ROM files, or Steam `resources.bin`
> archives.** Players must compile their own `.vpk` from their own legally dumped ROM.

---

## 2. Architecture Overview

### 2.1 Vita-Exclusive Build System (`CMakeLists.txt`)

- `CMakeLists.txt` requires the VitaSDK toolchain (`if(NOT VITA) message(FATAL_ERROR ...)`) and compiles strictly the
  PlayStation Vita runtime (`RUNTIME_SOURCES`) and statically linked recompiled game library (`egg_vita_game`).
- **Runtime-only static library mode (`-DEGG_RUNTIME_LIB_ONLY=ON`):** builds only `libeggoftime_runtime.a` and
  static `libSDL3.a` with zero ROM or recompiled game code, used by `.github/workflows/release-builder.yml` and
  `tools/package_vita_builder.py` to produce clean Portable Builder releases.
- All non-Vita platform modules and mods (desktop windowing/shaders, Android storage/vpad, FFmpeg cutscenes/music/sound
  mods, HD texture dumps/mods, ROM patchers, Steam PC presence/room-edges/achievements, RetroAchievements, and local
  achievements) are completely removed from the repository.
- `SDL3` (pinned v3.4.18 via `FetchContent`) is compiled statically with `SDL_VIDEO=OFF`, `SDL_RENDER=OFF`,
  `SDL_GPU=OFF`, `SDL_DIALOG=OFF`, `SDL_CAMERA=OFF`, `SDL_SENSOR=OFF`, and `SDL_HAPTIC=OFF`, keeping only Audio,
  Joystick, and Events.
- Strict compiler warnings are encapsulated in the `egg_warnings` `INTERFACE` target
  (`-Wall -Wextra -Wformat=2 -Wno-unused-parameter -fwrapv`) applied `PRIVATE` to `eggoftime` without polluting
  `SDL3` or generated game code.
- Base Vita flags: `-O2 -g -DNDEBUG -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -ffunction-sections -fdata-sections -fno-strict-aliasing`, linked with `-Wl,--gc-sections` and `-Wl,-Map,<build>/eggoftime.map`.
- Hot runtime translation units compiled with `-O3 -ftree-vectorize -DNDEBUG`: `runtime/video.c`, `runtime/spu.c`,
  `runtime/vita_gxm.c`, and `runtime/hle_nitro.c`.
- SCE stub libraries linked `PRIVATE` after `SDL3::SDL3`: `SceGxm_stub`, `SceDisplay_stub`,
  `SceKernelDmacMgr_stub`, `ScePower_stub`, `SceCommonDialog_stub`, `SceCtrl_stub`, `SceTouch_stub`,
  `SceAudio_stub`, `SceAudioIn_stub`, and `m`.

### 2.2 Memory Budget, NitroROM Pager & Storage (`main.c`, `boot.c`, `card.c`, `state.c`, `thread.c`)

- **Heap & Stacks:** `_newlib_heap_size_user` is `96 MiB`; `sceUserMainThreadStackSize` is `2 MiB`; `arm9` defaults
  to an `8 MiB` OS stack (overridable via `EGG_VITA_ARM9_STACK_KB`, clamped to `256`–`32768` KiB).
- **Coroutine Stack Arena:** `runtime/thread.c` places its `6 MiB` coroutine arena inside `arm9`'s OS stack so
  `SceThreadmgr` stack-bounds validation succeeds, guarded by 64-byte `0xDEADC0DEu` head/tail canaries verified on
  deallocation, pre-resume, and post-resume.
- **16 MiB Clock-Paged NitroROM Cache:** Instead of mapping the full 128 MiB ROM into RAM, Vita allocates a 16 MiB
  `SCE_KERNEL_MEMBLOCK_TYPE_USER_RW` cache (`256` pages × `64 KiB`, ~2 MiB initial preload) backed by an open file
  descriptor protected by a `SceKernelLwMutexWork` (`SCE_KERNEL_ATTR_THREAD_FIFO`).
- **Save Coalescing & State Buffers:**
  - `runtime/card.c` coalesces SPI flash page writes with a 350 ms debounce in `card_tick()` and forces synchronous
    flushes via `card_flush_now()` before save states, reboot, and clean exit, eliminating multi-second storage stalls.
  - `runtime/state.c` allocates a temporary `16 MiB` `SCE_KERNEL_MEMBLOCK_TYPE_USER_RW` block (`egg_state_tmp`) and
    frees it immediately after serialization; background writes are pinned to Core 2 at priority 140.
  - Periodic background auto-snapshots are omitted; resume point is saved on clean exit.
- **Clean Shutdown:** `main.c` saves the resume point, waits for pending state writes, stops the game thread, flushes
  pending SPI saves, shuts down SPU, video, `SceGxm`, ROM file handles, profiler logs, and SDL3 before calling
  `sceKernelExitProcess(0)`.

### 2.3 Recompiler Optimizations & NitroSDK HLE (`recomp.h`, `tools/recomp/`, `runtime/hle_nitro.c`)

- `runtime/recomp.h` inlines `RT_IS_ITCM` (`0x01FF8000`, 32 KiB) into `rt_r*`/`rt_w*` fast-paths, marks
  `rt_ret_push`/`rt_ret_pop` `always_inline` (omitting overflow checks under `NDEBUG`), and provides a `RT_CALL_LEAF`
  fast-path.
- `tools/recomp/translate.py` performs backward per-basic-block Dead-Flag Elimination (`live_flags` N/Z/C/V) and
  marks generated function resume checks with `__builtin_expect(resume != 0, 0)`.
- `runtime/hle_nitro.c` + `tools/recomp/overrides.txt` provide 10 verified NitroSDK `MI_*` / LZ77 HLE routines
  that fast-path contiguous host RAM and 16 KiB VRAM spans (updating dirty masks and dispatch invalidation) with
  exact `rt_r*`/`rt_w*` fallbacks for MMIO or cross-region accesses:

| ARM9 Address (`main`) | HLE Handler (`runtime/hle_nitro.c`) |
|---|---|
| `0x02009794` | `hle_mi_cpu_clear16` |
| `0x020097ac` | `hle_mi_cpu_copy16` |
| `0x020097c8` | `hle_mi_cpu_clear32` |
| `0x020097dc` | `hle_mi_cpu_copy32` |
| `0x020097f4` | `hle_mi_cpu_clear32` |
| `0x02009840` | `hle_mi_cpu_copy32` |
| `0x02009894` | `hle_mi_cpu_fill8` |
| `0x02009928` | `hle_mi_cpu_copy8` |
| `0x02009a60` | `hle_mi_uncompress_lz8` |
| `0x02009b40` | `hle_mi_uncompress_lz16` |

### 2.4 16-bit NEON Video Pipeline & 3-Core SMP Scheduler (`video.c`, `single_screen.c`, `sched.c`, `spu.c`)

- **16-bit Pixel Pipeline:** Internal buffers use `uint16_t` `U1U5U5U5_ABGR` (`BGR555 | 0x8000u`), avoiding
  32-bit `ABGR8888` expansion copies.
- **ARM NEON Rasterization:** `mix_strip` segments scanlines by horizontal invariant spans (`WIN0`/`WIN1`/room clip/
  margins) and composites 8 pixels per iteration with `uint16x8_t` (`vld1`/`vbsl`/`vst1`), paired with per-frame
  `oam_rows`, conditional `bgline` clearing, and 16-bit `compose_title_px16`/`compose_menu_px16`.
- **3-Core Thread Affinity Layout:**

| Core (Affinity Mask) | Threads & Priorities | Responsibility |
|---|---|---|
| Core 0 (`0x10000`) | `arm9` (prio 76) | Recompiled game logic, per-line PPU register capture, 4 KiB VRAM dirty pages, `rt_halt()` idle sleep |
| Core 1 (`0x20000`) | `egg_ppu_w0` (prio 76) | 16-row atomic band PPU rasterization + single-screen composition |
| Core 2 (`0x40000`) | `spu` worker (prio 64), `main` (prio 68), `poll_ticker` (prio 72), `egg_ppu_w1` (prio 88), state writer (prio 140), optional `vita_log_writer` | Audio mixing (512-frame hint, atomic 16-channel snapshots), `SceGxm` presentation, native `SceCtrl`/touch polling, secondary PPU bands, async I/O |

- Double-buffered `PpuFrameSnap[2]` decouples Core 0 from PPU workers; completed frames are published lock-free into
  triple-buffered `VideoPub[3]` synchronized via `sceKernelSetEventFlag`/`sceKernelWaitEventFlag`.

### 2.5 Direct `SceGxm` Presenter, Native Controls & Touch (`vita_gxm.c`, `display.c`, `controls.c`, `ui_buttons.c`)

- **Static CDRAM Budget (~9.25 MiB):** `3 × 2 MiB` `960×544` `A8B8G8R8` display buffers + `~3.25 MiB` streaming
  `U1U5U5U5_ABGR` 8 px-aligned `LINEAR` triple-buffers and overlay/minimap textures; `parameterBufferSize` set to
  `2 MiB`, `SceGxmDepthStencilSurface` disabled (`0 B`), and `3 × 64 KiB` uncached vertex rings.
- **TBDR Optimizations:** Direct write-combined CPU uploads to CDRAM (with unrolled 32 px NEON path when SNES gamma
  color correction is active), opaque primary quad with `blend_info_none` for PowerVR Hidden Surface Removal (HSR),
  black border quads instead of full-screen clear, tight non-zero bounding box UI overlay quad, and cached
  `minimap_cutout()`.
- **Display Filters:** `Pixel` (default), 2-pass `Sharp` (lazy `2 MiB` offscreen render target), and `Smooth`
  (Bilinear).
- **Native PS Vita Controls & Right Analog Stick (`controls.c`, `ui_buttons.c`):**
  - Polled directly via `sceCtrlPeekBufferPositive(0, &pad, 1)` under `SCE_CTRL_MODE_ANALOG` (zero SDL gamepad or
    keyboard code).
  - Supports **16 mappable Vita inputs**: 12 digital buttons (`Cross`, `Circle`, `Square`, `Triangle`, `L`, `R`,
    `START`, `SELECT`, D-pad 4 directions) + **4 Right Analog Stick directions** (`RS UP`, `RS DOWN`, `RS LEFT`,
    `RS RIGHT` via `rx`/`ry` thresholds `< 64` / `> 192` with dominant-axis diagonal resolution during rebinding).
  - Left Analog Stick always mirrors the D-pad.
  - Controls UI renders a single Vita-native binding column with PlayStation geometric face icons and Vita pill badges;
    mappings are persisted in `ux0:data/eggoftime/controls.ini` (`pad.<action> = <input>`, with automatic migration of
    legacy SDL button names).
- **Front Touchscreen:** Direct `<psp2/touch.h>` polling (`sceTouchPeek > 0`) mapped natively to `960×544`, enabling
  touch across composed single-screen game menus (`VideoPub.origin[]`), touch System Settings (simultaneous physical
  button + touch control across 6 Vita sections: *Game*, *Screens*, *Picture*, *Sound*, *Cheats*, *Controls*), and
  selectable DS/Touch battle UI.

### 2.6 Multilingual UI, Steam Text-Only Loader & LiveArea Assets

- **System Settings UI:** Supports `Auto` plus all 9 UI languages (*System Settings > Menu language*) with built-in
  European bitmap glyphs (`runtime/ui_font.c`, `runtime/gfx_font.c`).
- **Optional Steam In-Game Text (`runtime/steam_edges.c`, `runtime/steam_text.c`):**
  - `runtime/steam_edges.c` is a minimal Vita-only `ARC1` archive reader that indexes strictly `Localize/*/msg/` text
    entries (no room-edge graphics, no FFmpeg audio/video, no desktop OS registry/path probing) from:
    1. `ux0:data/eggoftime/resources.bin`
    2. `ux0:data/eggoftime/steam/resources.bin`
    3. `ux0:data/eggoftime/Steam/resources.bin`
    4. `app0:resources.bin` (only present if you pass `-DEGG_VITA_STEAM_RESOURCES=<file>` during a personal build)
  - **Experimental in v0.5.1.** Some Japanese, Korean and Chinese characters may still be hard to read.
  - The Builder and CMake package `res/vita/fonts/` in every VPK, including builds that load Steam text later.
    The runtime loads native Fusion Pixel masks from `app0:fonts/<lang>.bin` and the matching fallback `app0:fonts/<lang>.otf` for `ja`, `ko`, `zh-Hans` or `zh-Hant`.
    If that file cannot load, it tries the old `ux0:data/eggoftime/fonts/NotoSansCJK-Regular.ttc` and regional TTF paths.
  - Maintainers can regenerate the subsets after Steam text updates with FontTools 4.69.1 and
    `python tools/subset_cjk.py NotoSansCJK-Regular.ttc resources.bin` using the trimmed nine-language archive.
    The [upstream collection](https://github.com/notofonts/noto-cjk/tree/main/Sans/OTC) is version 2.004
    (SHA-256 `b76b0433203017ca80401b2ee0dd69350349871c4b19d504c34dbdd80541690a`).
    Then put the 8 px and 10 px proportional TTF ZIPs from [Fusion Pixel 2026.11.10](https://github.com/TakWolf/fusion-pixel-font/releases/tag/2026.11.10) in one directory and run
    `python tools/font/fusion_tables.py <directory>` with Pillow 13 and FontTools installed.
    Keep both license files with the fonts. No build-time font tools are needed by players.
  - Native glyphs reserve the last column for spacing. Korean syllables can take one more pixel than in v0.5.
    The European DS text buffers support 10 rows for dialogue and 8 for small text. A 12 px face needs 11 ink rows before adding a shadow.
- **LiveArea Packaging (`res/vita/sce_sys/`):** Standard `libpng` indexed PNG8 assets (`bit_depth=8`, `color_type=3`,
  non-interlaced, `IHDR`/`PLTE`/`IDAT`/`IEND` only): `icon0.png` (`128×128`), `pic0.png` (`960×544`),
  `livearea/contents/bg0.png` (`840×500`, < 128 KiB), `livearea/contents/startup.png` (`280×158`), and
  `livearea/contents/template.xml` (`style="a1"`, `content-rev="2"`).

---

## 3. Cross-Compiling for PlayStation Vita

### Prerequisites

- **[VitaSDK](https://vitasdk.org/)** installed with `VITASDK` set in your environment (`arm-vita-eabi-gcc`,
  `vita-mksfoex`, `vita-pack-vpk`, `vita-parse-core`).
- **CMake 3.25+** and **Ninja**.
- **Python 3** with **Capstone** (`pip install capstone`).
- **[ds-decomp (`dsd`) v0.12.1](https://github.com/AetiasHax/ds-decomp/releases)** in `tools/dsd/` or on `PATH`.
- Your own unmodified *Chrono Trigger* (Nintendo DS) ROM dump.

### Build Steps

1. **Extract your ROM** (never commit the extracted directory):

   ```sh
   dsd rom extract --rom path/to/CT.nds --output-path extract-eu
   ```

2. **Configure with the VitaSDK toolchain:**

   ```sh
   cmake -S . -B build-vita -G Ninja \
     -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
     -DEGG_EXTRACT=extract-eu
   ```

   Optional CMake cache flags:
   - `-DEGG_VITA_STACK_USAGE=ON` — emits GCC `.su` stack-usage reports for static frame auditing.
   - `-DEGG_VITA_STEAM_RESOURCES=path/to/trimmed/resources.bin` — bundles your own trimmed `resources.bin` (created
     with `tools/pack_steam_langs.py`) into `app0:resources.bin` for personal use only. Never distribute the resulting
     VPK.

3. **Build the VPK:**

   ```sh
   cmake --build build-vita
   ```

4. **Outputs in `build-vita/`:**
   - `eggoftime.vpk` — installable PlayStation Vita package (`EGGT00001`).
   - `eggoftime.self` — signed/packaged Vita executable.
   - `eggoftime.elf` — unstripped ELF with DWARF debug symbols (`-g`); keep this locally to symbolize crash dumps.
   - `eggoftime.map` — linker symbol map.

### Generating a Trimmed Steam `resources.bin` (Optional)

If you own *Chrono Trigger* on Steam, `tools/pack_steam_langs.py` extracts only `Localize/*/msg/` text entries (~2.7
MiB, 774 files across all 9 languages) and verifies round-trip decompression:

```sh
python3 tools/pack_steam_langs.py "<Steam>/steamapps/common/Chrono Trigger/resources.bin" resources.bin
```

Copy `resources.bin` to `ux0:data/eggoftime/resources.bin` on your Vita.

### Automated Portable Builder & Release Pipeline

- `.github/workflows/release-builder.yml`: runs on every published GitHub Release (`v*`). Builds `libeggoftime_runtime.a`
  and `libSDL3.a` using the exact same pinned VitaSDK snapshot (`sdk-snapshot-20261213.1005.1`, newlib `4.6.0`) as the
  bundled Windows toolchain with `-DEGG_RUNTIME_LIB_ONLY=ON` (verifying zero game symbols via `nm` and enforcing
  `jmp_buf`/newlib ABI parity via `vitasdk_abi.json`), packages `EggOfTime-Vita-Builder-<tag>-win64.zip`
  (`tools/package_vita_builder.py --portable-win64`, bundling a trimmed hard-float VitaSDK Windows x64 toolchain,
  embedded Python 3.12.8 + Capstone, `dsd.exe` v0.12.1, LiveArea assets, recompiler scripts, and `Build_VPK.bat` /
  `build_vpk.py` local web UI), uploads it to the Release, and triggers `.github/workflows/pages.yml` to refresh
  `https://hctrrb.github.io/egg-of-time-vita/`.
- Local packaging command (from a completed `build-vita/`):

  ```sh
  python tools/package_vita_builder.py --version v0.5.1 --build-dir build-vita --out-dir dist-builder --portable-win64
  ```

---

## 4. Deployment, Profiling & Debugging on Hardware

### Runtime Switches (`ux0:data/eggoftime/egg_env.txt`)

Environment variables can be passed via `KEY=VALUE` lines in `ux0:data/eggoftime/egg_env.txt`:

| Variable | Values | Effect |
|---|---|---|
| `EGG_VITA_PROFILE` | `0` (default) / `1` | Enables async performance logging to `ux0:data/eggoftime/eggoftime_perf.log` |
| `EGG_VITA_DIAG` | `0` (default) / `1` | Runs the Vita display diagnostic test screen on startup |
| `EGG_VITA_ARM9_STACK_KB` | `256`–`32768` (default `8192`) | Overrides `arm9` thread stack size in KiB |

Example `egg_env.txt` for hardware profiling:

```ini
EGG_VITA_DIAG=0
EGG_VITA_PROFILE=1
```

### Logs & Crash Dumps

- **General runtime log:** `ux0:data/eggoftime/eggoftime.log` (overwritten on each launch; records clock
  frequencies, free USER/CDRAM/PHYCONT memory checkpoints, and boot milestones).
- **Performance telemetry:** `ux0:data/eggoftime/eggoftime_perf.log` (when `EGG_VITA_PROFILE=1`).
- **Crash analysis:** Copy any `ux0:data/psp2core-*.psp2dmp` file from the Vita and decode it against the exact
  matching `eggoftime.elf` from your build:

  ```sh
  vita-parse-core psp2core-*.psp2dmp build-vita/eggoftime.elf
  ```

- **Updating LiveArea assets cleanly:** When reinstalling a VPK with updated `sce_sys/` LiveArea images, remove the
  previous `EGGT00001` bubble first so Vita OS refreshes `ur0:appmeta/EGGT00001/`.

---

## 5. Known Issues & Pending Work

- **Extras (`ov009`) temporarily disabled:** Selecting **Extras** on the Title screen is intercepted in
  `runtime/patches.c` (`rt_ct_scene_result`, `next_state == 6 || 7`, `action == 3`) and redirects cleanly back to the
  Title menu (`state 4`) with a localized notice while real-hardware freezes/bugs in Extras sub-scenes (Theater,
  Gallery, Music, Dojo, Item, Endings, Atlas) are investigated and fixed.
- **Hardware validation:** Full on-device verification of right-stick rebinding, LiveArea rendering, Core 0 `rt_halt()`
  idle relief, debounced save smoothness, front touch across menus/System Settings/DS battle UI, and
  `eggoftime_perf.log` telemetry is ongoing.

---

## 6. References & Attributions

- **Upstream project:** [Egg of Time](https://github.com/power-pudu/egg-of-time) by Power Pudu (MIT License) —
  original static recompiler, Nintendo DS hardware runtime, widescreen/single-screen design ([DESIGN.md](../DESIGN.md)),
  and decompilation notes ([NOTES.md](../NOTES.md)).
- **PlayStation Vita SDK:** [VitaSDK](https://github.com/vitasdk) (`arm-vita-eabi-gcc`, `vita.toolchain.cmake`,
  `vita.cmake`, `vita-mksfoex`, `vita-pack-vpk`, `vita-parse-core`).
- **SDL3 & Precompiled `SceGxm` Shaders:** [libsdl-org/SDL](https://github.com/libsdl-org/SDL) (v3.4.18, zlib
  License). The precompiled `.gxp` shaders embedded in `runtime/vita_gxm.c` originate from
  `src/render/vitagxm/SDL_render_vita_gxm_shaders.h` (Copyright (C) 1997-2026 Sam Lantinga `<slouken@libsdl.org>`,
  zlib License).
- **DS Decompilation & Analysis:** [ds-decomp (`dsd`)](https://github.com/AetiasHax/ds-decomp) and
  [dsd-ghidra](https://github.com/AetiasHax/dsd-ghidra) by AetiasHax; [Capstone](https://www.capstone-engine.org).
- **Hardware Documentation:** [GBATEK](https://problemkaputt.de/gbatek.htm) (Nintendo DS architecture) and VitaSDK
  `psp2` headers.
- **Bundled / Font Dependencies:** [minicoro](https://github.com/edubart/minicoro) (MIT),
  [stb_truetype](https://github.com/nothings/stb) (MIT / Public Domain), PixelMplus10 (M+ FONTS PROJECT), and
  Fusion Pixel Font 10px (TakWolf, SIL OFL 1.1).
