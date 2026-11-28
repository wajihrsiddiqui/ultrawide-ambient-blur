# Recommended settings

[← Back to the README](../README.md)

The quickest way to a good result is a built-in preset, then small adjustments. This page lists what each preset does,
plus suggestions for common monitors and uses.

## Built-in presets

### Ambient Edge Blur → Preset

Choosing a preset fills in the settings below it; the source to extend stays as it is. Adjust anything afterwards.

| Preset | Edge Style | Stretch Source | Blur Radius | Blur Spread | Edge Feathering | Glow Brightness | Good for |
|---|---|---|---|---|---|---|---|
| **Balanced** (the defaults) | Mirror | – | 320 px | 1024 px | 32 px | 100% | Everyday use |
| **Subtle** | Mirror | – | 512 px | 600 px | 24 px | 60% | Competitive games, and OLEDs: less light means less automatic dimming |
| **Bias lighting** | Stretch | 0% | 384 px | 2048 px | 32 px | 80% | Smooth bands of colour, like LED strips behind a screen |
| **ScreenX-style** | Stretch | 8% | 160 px | 4096 px | 48 px | 90% | Cinematic and story games: the scene seems to continue onto the sides |

The pixel values suit 1440p canvases. Blur Radius is measured in canvas pixels, so on a 2160-pixel-tall canvas use
about 1.5× the values, and on a 1080-pixel-tall one about 0.75×.

### SDR to HDR → Display

Choosing a display fills in **HDR Peak Brightness**. It leaves Paper White alone, because that depends on your room
and OBS's SDR White Level rather than the display.

| Entry | Peak Brightness |
|---|---|
| Your HDR monitors, listed by name with *(detected)* | The peak Windows reports for that monitor |
| OLED monitor, True Black 400 mode | 450 nits |
| OLED monitor, 1000-nit mode | 1000 nits |
| LCD monitor, DisplayHDR 400 | 400 nits |
| LCD monitor, DisplayHDR 600 | 600 nits |
| Mini-LED or DisplayHDR 1000 monitor | 1000 nits |

Only monitors that currently have Windows HDR turned on are detected.

## By monitor

### Canvas size and Blur Spread

Set OBS's canvas (*Settings → Video → Base (Canvas) Resolution*) to your monitor's resolution, and fit the 16:9
picture to its full height (Ctrl+F). Blur Spread sets how bright the glow still is at the screen's edge:

| Monitor | 16:9 picture | Each side | Spread to fade out at the edge | Half brightness at the edge | Nearly full brightness |
|---|---|---|---|---|---|
| 21:9, 2560×1080 | 1920×1080 | 320 px | 320 | 640 | 1280 |
| 21:9, 3440×1440 | 2560×1440 | 440 px | 440 | 880 | 1760 |
| 21:9, 3840×1600 | 2844×1600 | 498 px | 500 | 1000 | 2000 |
| 21:9, 5120×2160 | 3840×2160 | 640 px | 640 | 1280 | 2560 |
| 32:9, 3840×1080 | 1920×1080 | 960 px | 960 | 1920 | 3840 |
| 32:9, 5120×1440 | 2560×1440 | 1280 px | 1280 | 2560 | 5120 |

### HDR displays

| Display | Peak Brightness | Paper White | Notes |
|---|---|---|---|
| OLED, True Black 400 mode (most OLED monitors) | 450 | 250–300 | 300 with Peak 450 looks close to native HDR |
| OLED, 1000-nit mode | 1000 | 250–300 | Big bright scenes dim automatically; lower Peak if brightness pumps |
| LCD, DisplayHDR 400 | 400 | 200–250 | Little headroom, so keep the boost small |
| LCD, DisplayHDR 600 | 600 | 250–300 | |
| Mini-LED or DisplayHDR 1000 | 1000 | 300 | |
| SDR monitor | – | – | Leave OBS in SDR and use Ambient Edge Blur on its own |

Then set OBS's **SDR White Level** and Windows' **SDR content brightness** to the same value as Paper White. The
[HDR guide](hdr-guide.md#paper-white-how-bright-everything-else-is) explains why.

## By use

| Use | OBS video settings | Ambient Edge Blur | SDR to HDR |
|---|---|---|---|
| Streaming or recording for others (Twitch, YouTube, Discord) | Color Format NV12, Color Space Rec. 709 | Balanced or Subtle | Steps aside by itself |
| Playing on your own HDR monitor through OBS | P010, Rec. 2100 (PQ); FPS 120 with a capture card | ScreenX-style or Balanced | A Display preset, Paper White matched to OBS |
| Recording in HDR | P010, Rec. 2100 (PQ); an HEVC or AV1 encoder | Any | As above |
| Competitive games | – | Subtle | – |
| Cinematic and story games | – | ScreenX-style | – |
| Retro 4:3 games | A Crop/Pad filter: 240 px each side at 1080p, 320 at 1440p, 480 at 2160p | Bias lighting | – |
| Consoles with a capture card | See the [capture card guide](capture-cards.md) | Any | Console HDR off |

Sharing HDR footage on Discord or as screenshots has its own pitfalls; see
[Sharing](hdr-guide.md#sharing-discord-screenshots-and-streams).
