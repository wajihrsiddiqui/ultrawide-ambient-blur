# Changelog

Notable changes to Ambient Edge Blur. Versions follow [semantic versioning](https://semver.org).

## 1.0.0 (2026-11-28)

First public release.

- **New default look:** the Stretch edge style with a light blur (Stretch Source 11%, Blur Radius 53 px, Blur Spread
  1632 px, Edge Feathering 87 px), so the sides look like a softly blurred continuation of the scene rather than a
  haze. Filters left at the old defaults switch to it; the **Ambient glow** preset brings the old look back.
- **Seam Blend:** for the Stretch style, starts the empty space with the picture's own edge continued straight out,
  then hands over to the stretched strip. It hides the join beside the picture and stops objects near an edge
  appearing twice.
- **Presets:** Ambient Edge Blur has a Preset list with five ready-made looks (ScreenX-style, Seamless, Subtle,
  Ambient glow, Bias lighting). SDR to HDR has a Display list that fills in Peak Brightness for common display types,
  and for your own HDR monitors, detected by name with the peak brightness Windows reports.
- SDR to HDR's default **Paper White** is now **300 nits** (was 200), matching OBS's default SDR White Level, so the
  game and your other SDR sources match out of the box.
- Releases are built by GitHub Actions against OBS 33.0.3 with the Visual Studio 2022 compiler, the same one OBS
  uses.
- The release ZIP includes the license and a short install note.
- New guides: recommended settings, HDR setup and tuning, consoles and capture cards, troubleshooting, and how it
  works.
- `aeb-preview`, built with the tests, renders an image through the filter with any settings, for tuning looks.
- Licensed under GPL-2.0-or-later.

## 0.2.0

- **Edge Style:** a new **Stretch (ScreenX-style)** option alongside Mirror, so movement in the glow keeps its
  direction.
- **Stretch Source:** how much of each edge is stretched.
- **Glow Brightness:** dims the glow without touching the picture.
- Building: a single CMake preset that uses the newest installed Visual Studio.

## 0.1.0

- First version of the **Ambient Edge Blur** and **SDR to HDR (Inverse Tone Mapping)** filters.
