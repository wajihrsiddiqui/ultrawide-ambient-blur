<p align="center">
  <img src="docs/media/banner.png" alt="Illustration: a 16:9 game in the middle of a 21:9 screen, with the empty sides filled by a soft, blurred glow that continues the picture" width="100%">
</p>

<p align="center">
  <a href="https://github.com/wajihrsiddiqui/ambient-edge-blur/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/wajihrsiddiqui/ambient-edge-blur?sort=semver&label=download"></a>
  <a href="https://github.com/wajihrsiddiqui/ambient-edge-blur/actions/workflows/build.yml"><img alt="Build status" src="https://github.com/wajihrsiddiqui/ambient-edge-blur/actions/workflows/build.yml/badge.svg"></a>
  <img alt="OBS Studio 33 or newer" src="https://img.shields.io/badge/OBS%20Studio-33%2B-302e31?logo=obsstudio&logoColor=white">
  <img alt="Windows 10 and 11, 64-bit" src="https://img.shields.io/badge/Windows-10%20%7C%2011%20x64-0078d4">
  <img alt="HDR: Rec. 2100 PQ" src="https://img.shields.io/badge/HDR-Rec.%202100%20PQ-8a2be2">
  <a href="LICENSE"><img alt="License: GPL-2.0-or-later" src="https://img.shields.io/badge/license-GPL--2.0--or--later-blue"></a>
</p>

**Ambient Edge Blur** is a free OBS Studio plugin for playing console games through a capture card on an ultrawide
OLED monitor. Consoles send a fixed 16:9 picture, which leaves black bars down both sides of a 21:9 screen. The plugin
fills them with a softly blurred continuation of the game, so the picture seems to carry on past its edges and the
whole panel stays in use. It comes with a second filter, **SDR to HDR**, that turns ordinary SDR games into HDR when
OBS outputs HDR.

<p align="center">
  <img src="docs/media/before-after.jpg" alt="The same game frame twice on a 21:9 screen. Top: black bars on both sides. Bottom: with Ambient Edge Blur, the sides continue the sky, hills and grass as a soft blur." width="100%">
</p>

<p align="center"><sub>Nintendo Switch 2 gameplay at 2560×1440 on a 3440×1440 canvas, with the default look. More
comparisons in <a href="docs/presets.md#screenx-style-or-seamless">Recommended settings</a>.</sub></p>

<!-- MEDIA: a short demo GIF fits well here (see docs/media/README.md). Remove these comment markers once it's added.
<p align="center">
  <img src="docs/media/demo.gif" alt="Describe what the GIF shows" width="100%">
</p>
-->

## Why it exists

Consoles such as the Nintendo Switch 2 only output 16:9, and most console games have no ultrawide option. Played at
full height on a 21:9 monitor, they leave about a quarter of the screen black: on a 3440×1440 panel, two 440-pixel
columns.

On an OLED, those bars cost more than looks. Every OLED pixel makes its own light and ages a little for every hour
it's lit. Long 16:9 sessions age the middle of the panel while the sides sit dark, and over time the difference can
show as a faint outline of the 16:9 area on full-screen content. Static black bars are one of the classic causes of
this uneven wear.

Ambient Edge Blur keeps the sides lit with colour and brightness that follow the game, so the whole panel ages more
evenly, and the extra width feels like part of the game instead of dead space. It's built for the capture-card setup:
the console plays into OBS, and you play on OBS's full-screen projector, with the glow tracking the picture in real
time. The [capture card guide](docs/capture-cards.md) walks through it end to end. It's a complement to your
monitor's own panel care (pixel refresh and the like), not a replacement.

## Features

- **Follows your game anywhere.** Move, resize, rotate, flip or crop the source and the glow follows instantly, even
  inside groups.
- **The scene carries on.** *Stretch* spreads the strip next to each edge across the empty space, like the side
  walls of a ScreenX cinema, so movement in the glow runs the same way as in the game. *Seam Blend* hides the join
  beside the picture. *Mirror* reflects the picture instead.
- **One-click presets.** Ready-made looks (ScreenX-style, Seamless, Subtle, Ambient glow, Bias lighting), and HDR
  settings for common displays, including your own HDR monitors, detected by name with their peak brightness.
- **Light on your GPU.** A Dual Kawase blur costs about 0.15 ms per frame at 3440×1440 on an RTX 5080, under 1% of a
  60 fps frame.
- **HDR from start to finish.** Everything runs in 16-bit linear light, so 10-bit HDR (Rec. 2100 PQ) stays intact.
  SDR to HDR lifts highlights up to your display's peak brightness without shifting colours.
- **Overlays stay sharp.** The glow sits behind the whole scene, so webcams, alerts and text draw on top of it.
- **Works with any video source:** game capture, window and display capture, and capture cards for consoles.

## What's included

| Filter | Add it to | What it does |
|---|---|---|
| **Ambient Edge Blur** | the **scene** (or a group) | Extends the chosen source past its edges, blurs it and draws it behind the scene. |
| **SDR to HDR (Inverse Tone Mapping)** | the **game source** | When OBS outputs HDR, keeps shadows and mid-tones at Paper White and lifts highlights up to Peak Brightness. |

## Requirements

- Windows 10 or 11, 64-bit
- OBS Studio 33 or newer (for OBS 30.1 to 32, [build it from source](#building-from-source))
- Any graphics card that runs OBS
- For HDR: an HDR display, and OBS set to HDR (see the [HDR guide](docs/hdr-guide.md))

## Install

1. Download `ambient-edge-blur-<version>-windows-x64.zip` from the
   [latest release](https://github.com/wajihrsiddiqui/ambient-edge-blur/releases/latest).
2. Close OBS.
3. Open the ZIP and drag the **ambient-edge-blur** folder into `C:\ProgramData\obs-studio\plugins`. ProgramData is
   hidden by default, so paste that path into File Explorer's address bar, and create the `plugins` folder if it isn't
   there. You should end up with `C:\ProgramData\obs-studio\plugins\ambient-edge-blur\ambient-edge-blur.dll`.
4. Start OBS. Both filters now appear when you add a filter.

To uninstall, close OBS and delete that `ambient-edge-blur` folder.

> [!NOTE]
> The plugin isn't code-signed. If Windows **Smart App Control** is on, Windows blocks unsigned plugins and OBS starts
> without it.

## Quick start

1. **Canvas:** in *Settings → Video*, set **Base (Canvas) Resolution** to your ultrawide resolution, for example
   3440×1440.
2. **Your game:** add a *Game Capture* (or *Window Capture*, or *Video Capture Device* for a console), then right-click
   it → *Transform → Fit to screen* (Ctrl+F) to centre it at full height.
3. **The glow:** right-click the **scene** in the *Scenes* dock → *Filters* → **+** → **Ambient Edge Blur**. It picks
   your game automatically. Try the **Preset** list for a ready-made look.
4. **HDR (optional):** add **SDR to HDR (Inverse Tone Mapping)** to the game source and switch OBS to HDR, as the
   [HDR guide](docs/hdr-guide.md) describes.

Keep the game as the bottom source with nothing solid underneath it: the glow fills the empty, transparent canvas.

> [!TIP]
> The glow filter goes on the **scene**, not on the game. A filter on a source can't draw outside that source.

Each filter shows a status line at the top of its settings that says whether it's working, or what to change.

## Settings

### Ambient Edge Blur

| Setting | Default | Range | What it does |
|---|---|---|---|
| Source to Extend | picked for you | sources in the scene | The source the glow comes from. Sources inside groups work too. |
| Preset | | ScreenX-style, Seamless, Subtle, Ambient glow, Bias lighting | Fills in the settings below with a ready-made look. See [Recommended settings](docs/presets.md). |
| Edge Style | Stretch | Mirror, Stretch | **Stretch (ScreenX-style)** spreads the strip next to each edge across the empty space, so movement keeps its direction. **Mirror** reflects the picture at its edges: the most detail, but movement near an edge runs the opposite way in the glow. |
| Stretch Source | 11% | 0–50% | Stretch only: how much of the picture, inward from each edge, is stretched. 0% repeats just the outermost pixels. |
| Seam Blend | 0% | 0–100% | Stretch only: how much of the empty space, starting beside the picture, continues the picture's own edge before the stretched strip takes over. Hides the join beside the picture and stops objects near an edge appearing twice. |
| Blur Radius | 53 px | 0–1024 px | How soft the glow is (twice the standard deviation of the equivalent Gaussian blur). |
| Blur Spread | 1632 px | 0–8192 px | How far the glow reaches before it fades out. |
| Edge Feathering | 87 px | 0–512 px | How gradually the picture's edge melts into the glow. Edges touching the canvas border are never feathered, so HUD rows stay sharp. |
| Glow Brightness | 100% | 0–100% | Dims the glow without touching the picture. |
| Measure GPU time | off | | Writes the filter's GPU time to the OBS log every 10 seconds and shows it in the settings. |

### SDR to HDR (Inverse Tone Mapping)

| Setting | Default | Range | What it does |
|---|---|---|---|
| Display | | your HDR monitors, common display types | Fills in Peak Brightness for your display. Your HDR monitors are listed by name with the peak Windows reports. |
| HDR Peak Brightness | 1000 nits | 100–10 000 | How bright the brightest parts of the SDR picture get. Set it to your display's peak. |
| SDR Paper White | 300 nits | 50–1000 | How bright everything else is. Match it to OBS's SDR White Level. |

## Guides

- **[Recommended settings](docs/presets.md):** what each preset does, plus suggestions by monitor (21:9, 32:9, OLED,
  LCD) and by use (streaming, playing through OBS, competitive, cinematic, retro games).
- **[HDR setup and tuning](docs/hdr-guide.md):** OBS's HDR settings, choosing Peak Brightness and Paper White,
  recording in HDR, and sharing HDR on Discord, streams and screenshots without it looking blown out.
- **[Consoles and capture cards](docs/capture-cards.md):** a walkthrough with a Nintendo Switch 2 and an Elgato 4K S,
  covering colour range, resolution, sound and smooth play-through.
- **[Troubleshooting](docs/troubleshooting.md):** the plugin doesn't show up, there's no glow, the picture is washed
  out, frames stutter, and more.
- **[How it works](docs/how-it-works.md):** the rendering pipeline, the maths and the tests behind it.

## Performance

| Setup | GPU time per frame |
|---|---|
| 3440×1440 HDR canvas, default settings, RTX 5080 | 0.15 ms on average |

To see the figure for your own machine, turn on *Diagnostics → Measure GPU time* in the filter's settings.

## Building from source

You need Visual Studio 2022 or 2026 with the *Desktop development with C++* workload, CMake 3.26 or newer, and an
installed OBS Studio 30.1 or newer. No OBS SDK is needed: the build reads your installed OBS, downloads the matching
headers and compiles against that exact version.

```powershell
git clone https://github.com/wajihrsiddiqui/ambient-edge-blur.git
cd ambient-edge-blur
cmake --preset default                          # uses the newest Visual Studio installed
cmake --build --preset release
ctest --preset release                          # unit tests + a headless OBS integration test
cmake --install build/default --config Release  # installs into C:\ProgramData\obs-studio\plugins
```

- **Release ZIP:** run `cpack -C Release` inside `build/default`.
- **Previewing a look:** `aeb-preview`, built with the tests, renders an image through the filter in a headless OBS,
  with any settings or preset (`preset=seamless`, `blur_radius=53`, `canvas=3440x1440`). Run it from OBS's
  `bin\64bit` folder; the usage line is at the top of [`tests/aeb-preview.cpp`](tests/aeb-preview.cpp).
- **Debugging:** open `build/default/ambient-edge-blur.sln` and press F5. Visual Studio starts your installed OBS with
  the fresh build, so nothing needs installing. Remove any installed copy first, so OBS doesn't load the plugin twice.
- **VS Code:** with the CMake Tools extension, choose the *Windows x64 (newest Visual Studio)* preset.
- **Older OBS:** builds for OBS 32 and earlier use OBS's legacy plugin layout automatically.
- **Releases** are built by [GitHub Actions](.github/workflows/build.yml) against the latest OBS release, with the
  Visual Studio 2022 compiler that OBS itself uses, so the plugin never needs a newer Visual C++ runtime than OBS.
  Pushing a version tag such as `v1.0.0` creates a draft release with the ZIP attached.

| Folder | Contents |
|---|---|
| `src/` | Both filters, plus math with no OBS dependency (`kawase-plan.hpp`, `tonemap-math.hpp`, `item-geometry.hpp`) |
| `data/` | Shaders (`effects/`) and UI text (`locale/`) |
| `cmake/` | Builds against your installed OBS without an SDK |
| `packaging/` | Files shipped in the release ZIP |
| `tests/` | Unit tests, the headless OBS integration test, and `aeb-preview` |
| `docs/` | Guides and media |

## Feedback and contributing

Found a bug or have an idea? [Open an issue](https://github.com/wajihrsiddiqui/ambient-edge-blur/issues/new/choose);
the form asks for the details that help most. Pull requests are welcome too, but please run `ctest --preset release`
first.

## Share your settings

Found a look you love? Post it in the
[Share your settings](https://github.com/wajihrsiddiqui/ambient-edge-blur/issues/1) thread: your monitor, what
you're capturing and the settings you landed on, ideally with a screenshot. Every monitor, console and game is a
little different, so your setup is the best head start the next person with the same gear can get, and the
standouts may find their way into the built-in presets.

## License

Ambient Edge Blur is free software, licensed under the
[GNU General Public License v2.0 or later](LICENSE), the same license as OBS Studio.

Copyright © 2026 wajihrsiddiqui

## Acknowledgements

- [OBS Studio](https://obsproject.com) and its contributors.
- The Dual Kawase blur, from Marius Bjørge's *Bandwidth-Efficient Rendering* (SIGGRAPH 2015).
- HDR maths from SMPTE ST 2084 (PQ) and ITU-R BT.2100, BT.2390 and BT.2408.

OBS Studio, Nintendo Switch, The Legend of Zelda, Elgato, Discord and ScreenX are trademarks of their respective
owners. This project isn't affiliated with or endorsed by any of them. The screenshots show gameplay, captured to
demonstrate the plugin; the game's images belong to their owners and aren't covered by this project's license.
