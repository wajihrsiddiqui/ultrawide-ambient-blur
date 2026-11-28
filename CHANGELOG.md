# Changelog

Notable changes to Ambient Edge Blur. Versions follow [semantic versioning](https://semver.org).

## 1.0.0 (2026-11-27)

First public release.

- SDR to HDR's default **Paper White** is now **300 nits** (was 200), matching OBS's default SDR White Level, so the
  game and your other SDR sources match out of the box.
- The release ZIP includes the license and a short install note.
- New guides: HDR setup and tuning, consoles and capture cards, troubleshooting, and how it works.
- Licensed under GPL-2.0-or-later.

## 0.2.0

- **Edge Style:** a new **Stretch (ScreenX-style)** option alongside Mirror, so movement in the glow keeps its
  direction.
- **Stretch Source:** how much of each edge is stretched.
- **Glow Brightness:** dims the glow without touching the picture.
- Building: a single CMake preset that uses the newest installed Visual Studio.

## 0.1.0

- First version of the **Ambient Edge Blur** and **SDR to HDR (Inverse Tone Mapping)** filters.
