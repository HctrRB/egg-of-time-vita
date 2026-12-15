## Pixel Perfect gameplay

v0.5 adds a 320 × 180 gameplay view that scales exactly 3× to 960 × 540 on PS Vita. The image is centered with two black rows above and below. For sharp pixels, press **SELECT** and check these settings in **System Settings**.

| Setting | Value |
| --- | --- |
| Layout | Top screen only |
| Aspect ratio | 16:9 |
| Zoom out | Off |
| Graphics filter | Off (Pixel) |

Zoom out remains available, but changes the gameplay scale. DS lower-screen menus retain their 4:3 proportions. Prerecorded movies keep their existing presentation.

> [!WARNING]
> **Japanese, Korean, Simplified Chinese and Traditional Chinese rendering is experimental (#2).** Some characters may still be hard to read or look alike, especially in small menus. If you see a problem, please share the language, scene and a screenshot in [issue #2](https://github.com/HctrRB/egg-of-time-vita/issues/2).

## Other changes since v0.4.1

- **Dialogs and menus.** Sharper text, revised shadows and spacing, and improved drawing of accents and thin punctuation. Dialog boxes near the edges move inside the visible area. Damage numbers stay anchored to their targets.
- **Display and input.** Updated title and battle layouts, touch coordinates and UI composition for the new viewport. Changes to parallel rendering address flickering text boxes and menus.
- **Steam languages.** The Builder includes four compact regional font subsets in every VPK. Only the selected region loads. No separate font installation is required. Missing regional fonts are logged, and older external fonts remain a fallback.
- **Performance.** The renderer reuses repeated background tiles, skips empty UI rows, batches adjacent VRAM copies and reduces texture transfers. Battle controls skip large transparent bands at integer scale. ARM NEON accelerates color conversion and full fades.
- **Diagnostics.** With profiling enabled, `slot_max_us` and `pipe_max_us` report peak waits for a free frame slot and the rendering pipeline in each logging interval.
- **Packaging.** The Windows Builder and CMake builds share the updated Vita linker layout.

## Install or update

1. Download **EggOfTime-Vita-Builder-v0.5-win64.zip** and extract it to a new folder. Use **SHA256SUMS.txt** to verify the download.
2. Run **Build_VPK.bat** with your own clean Nintendo DS ROM. For the nine Steam text languages, select your own full or trimmed `resources.bin` as well.
3. Install your locally generated VPK with VitaShell. Keep your ROM at `ux0:data/eggoftime/CT.nds`. Existing users can keep their ROM, settings and saves. Back up saves before updating.

The download contains the Builder only. No ROM, Steam text archive or game VPK is distributed.

## Testing and known limits

The Vita build and synthetic pixel comparisons passed. Final on-device validation of transitions, CJK readability, frame pacing and battery use is still pending. Title-screen Extras remains temporarily disabled.
