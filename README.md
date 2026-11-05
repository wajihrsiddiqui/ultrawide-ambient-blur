# Ambient Edge Blur for OBS Studio

Fills the empty canvas around a source (for example a 16:9 game on a 21:9 canvas) with a soft, mirrored glow of the
source's own edges, and optionally expands SDR games to HDR. Windows, OBS Studio 30.1 or newer.

| Filter | Add it to | What it does |
|---|---|---|
| **Ambient Edge Blur** | the **scene** (or a group) | Mirrors the chosen source's edges outward, blurs them (Dual Kawase) and draws the result behind the scene. Follows the source's position, scale, rotation, flip, crop and Crop to Bounding Box as you change them. |
| **SDR to HDR (Inverse Tone Mapping)** | the **game capture** | When OBS outputs HDR, keeps shadows and mid-tones at Paper White and expands highlights up to Peak Brightness. |

Measured cost on an RTX 5080, 3440×1440 HDR canvas, default settings: about **0.14 ms of GPU time per frame**.
Turn on *Diagnostics → Measure GPU time* to see the figure for your machine.

## Setting it up in OBS

1. **HDR output (optional):** in *Settings → Advanced → Video* set Color Format to **P010** and Color Space to
   **Rec. 2100 (PQ)**. Set **SDR White Level** to the same value as the filter's Paper White so overlays and other SDR
   sources match the game's mid-tones.
2. **SDR to HDR:** right-click the game capture → *Filters* → add **SDR to HDR (Inverse Tone Mapping)**.
3. **Ambient Edge Blur:** right-click the **scene** in the Scenes dock → *Filters* → add **Ambient Edge Blur**. It
   selects your game capture automatically; change *Source to Extend* if needed.

A filter on the game capture itself cannot draw outside the game's own rectangle, which is why the ambient filter goes
on the scene.

### Ambient Edge Blur settings

| Setting | Default | Range | Effect |
|---|---|---|---|
| Source to Extend | automatic | items in the scene | The source whose edges are extended (items inside groups work too). |
| Edge Style | Mirror | Mirror, Stretch | How the picture continues past its edges. **Mirror** reflects it: the most detail, but movement near an edge runs the opposite way in the glow. **Stretch (ScreenX-style)** spreads the strip next to each edge across the empty space, so movement keeps its direction. |
| Stretch Source | 10 % | 0–50 % | Stretch only: how much of the picture, inward from each edge, is stretched across the empty space. 0 % repeats only the outermost pixels. |
| Blur Radius | 320 px | 0–1024 px | Blur size: twice the standard deviation of the equivalent Gaussian blur. |
| Blur Spread | 1024 px | 0–8192 px | How far beyond the edges the glow reaches before it has faded out. |
| Edge Feathering | 32 px | 0–512 px | Gradient just inside the source's edge that dissolves the sharp picture into the glow. Edges on the canvas border are never feathered. |
| Glow Brightness | 100 % | 0–100 % | Brightness of the glow compared with the picture's edges. |
| Measure GPU time | off | | Writes the filter's GPU time to the OBS log every 10 seconds and shows it in the properties. |

### SDR to HDR settings

| Setting | Default | Range | Effect |
|---|---|---|---|
| HDR Peak Brightness | 1000 nits | 100–10000 nits | Where SDR 100 % white lands. Match your display's peak brightness. |
| SDR Paper White | 200 nits | 50–1000 nits | Brightness of shadows and mid-tones. |

### Good to know

- The glow sits **behind** everything in the scene and fills transparent canvas. An opaque background source covers
  it; overlays outside the game stay sharp on top of it.
- An overlay that straddles the game's edge is feathered together with the game.
- **HDR and cropped items:** OBS draws a scene item that is cropped, uses *Scale Filtering* or a non-default blend mode
  through an SDR intermediate texture, which would tone-map HDR back to SDR. *SDR to HDR* detects this, passes the
  source through and shows a warning. To keep HDR, crop with a **Crop/Pad** filter placed above *SDR to HDR*, set
  *Scale Filtering* to **Disable** and use the **Normal** blend mode.

## Building

Requirements: Windows 10/11 x64, an installed OBS Studio (30.1+), Visual Studio 2022 or 2026 with the
*Desktop development with C++* workload, and CMake 3.26+. The build uses the newest Visual Studio installed (OBS 33 is
itself built with Visual Studio 2026). It finds the installed OBS, downloads the libobs headers for exactly that version
(cached in `.deps/`) and generates the import library from your `obs.dll`. After an OBS update it reconfigures itself on
the next build.

```powershell
cmake --preset default
cmake --build --preset release
ctest --preset release                          # unit tests + headless OBS integration test
cmake --install build/default --config Release  # -> %ProgramData%\obs-studio\plugins\ambient-edge-blur
```

- **VS Code:** with the CMake Tools extension, choose the *Windows x64 (newest Visual Studio)* configure preset.
- **ZIP for sharing:** run `cpack -C Release` inside `build/default`, then extract the archive into
  `%ProgramData%\obs-studio\plugins`.
- **Debugging:** open `build/default/ambient-edge-blur.sln` and press F5. Visual Studio starts your installed OBS with
  the freshly built plugin (through `OBS_PLUGINS_PATH`), so nothing needs installing. Remove any installed copy first so
  OBS doesn't see the plugin twice.
- **Plugin layout:** builds for OBS 33+ use OBS's modern plugin layout (`<plugin>\<plugin>.dll` plus `<plugin>\data`,
  with a `manifest.json` for the Plugin Manager); builds for older OBS use the legacy `bin\64bit` layout.
- **Windows Smart App Control** blocks unsigned, self-built binaries, including this plugin inside OBS. Either turn it
  off or sign the binaries with a publicly trusted code-signing certificate.

## Tests

- `tests/unit-tests.cpp`: blur-size schedule, the inverse tone mapping curve (continuity, monotonicity, exact peak),
  scene-item geometry and the reproduction of OBS's Crop to Bounding Box math.
- `tests/obs-host-test.cpp`: starts libobs from your OBS installation with no OBS window (Direct3D 11), loads the plugin
  through OBS 33's own plugin discovery, renders scenes and checks pixels in SDR and HDR, measures GPU time (must be
  under 1 ms) and fails on logged errors or leaked allocations. Set `AEB_TEST_DUMP_DIR` to a folder to also save the
  rendered frames as BMP files.

## Source layout

| Path | Contents |
|---|---|
| `src/` | Both filters, plus math headers with no OBS dependency (`kawase-plan.hpp`, `tonemap-math.hpp`, `item-geometry.hpp`) |
| `data/effects/` | Shaders: `ambient-edge-blur.effect`, `sdr-to-hdr.effect` |
| `data/locale/` | UI text |
| `cmake/` | Build support for the installed OBS (`FindLocalOBS.cmake`, `obs-pe-tool.ps1`) and file templates |
| `tests/` | Unit and integration tests |
