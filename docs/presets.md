# Recommended settings

[← Back to the README](../README.md)

The quickest way to a good result is a built-in preset, then small adjustments. This page lists what each preset does,
plus suggestions for common monitors and uses.

## Built-in presets

### Ambient Edge Blur → Preset

Choosing a preset fills in the settings below it; the source to extend stays as it is. Adjust anything afterwards.

| Preset | Edge Style | Stretch Source | Seam Blend | Blur Radius | Blur Spread | Edge Feathering | Glow Brightness | Good for |
|---|---|---|---|---|---|---|---|---|
| **ScreenX-style** (the defaults) | Stretch | 11% | 0% | 53 px | 1632 px | 87 px | 100% | The scene seems to carry on past its edges: a softly blurred continuation, not a haze |
| **Seamless** | Stretch | 11% | 50% | 53 px | 1632 px | 87 px | 100% | The same, without a visible join beside the picture or objects appearing twice there |
| **Subtle** | Stretch | 11% | 0% | 80 px | 600 px | 64 px | 60% | Competitive games: dimmer sides distract less and reduce an OLED's automatic dimming, at the cost of slightly less even wear |
| **Ambient glow** | Mirror | – | – | 320 px | 1024 px | 32 px | 100% | A soft haze of the edge colours |
| **Bias lighting** | Stretch | 0% | 0% | 384 px | 2048 px | 32 px | 80% | Smooth bands of colour, like LED strips behind a screen |

The pixel values suit 1440p canvases. They're measured in canvas pixels, so on a 2160-pixel-tall canvas use about
1.5× the values, and on a 1080-pixel-tall one about 0.75×. The percentages work at any size.

On an OLED, the sides wear about as evenly as the rest of the panel when Glow Brightness is near 100% and the glow
reaches the screen's edge, as ScreenX-style and Seamless do. Lower values trade some of that for a calmer picture.

#### ScreenX-style or Seamless?

Both stretch the strip next to each edge across the empty space, so movement in the glow runs the same way as in the
game. On its own, that puts the strip's inner end right against the picture's edge. The two don't quite match, so a
join shows beside the picture, and an object near the edge can appear a second time just outside it.

**Seam Blend** fixes that. It starts the empty space with the picture's own edge, continued straight out, and hands
over to the stretched strip further out. ScreenX-style shows more moving detail right beside the picture; Seamless
looks more like one continuous image. Try both in motion. If you like Seamless but want more movement near the
picture, lower Seam Blend to 25–35%. Raise it towards 100% for a calmer glow that mostly continues the edge colours.

In the forest below, look at the bottom-right corner. ScreenX-style shows a pale second copy of the stone platform
beside the picture, while Seamless continues the dark forest at the picture's edge. In the field, ScreenX-style puts
pale haze from further inside the picture next to its edges, and Seamless carries the sky, tree line and grass
straight out.

![The same forest frame twice. Top, ScreenX-style: a pale copy of the stone platform appears in the empty space beside the picture's bottom-right corner. Bottom, Seamless: the empty space continues the dark forest at the picture's edge instead.](media/screenx-vs-seamless-forest.jpg)

![The same field frame twice. Top, ScreenX-style: pale haze from further inside the picture sits beside its edges. Bottom, Seamless: the sky, tree line and grass continue straight out of the picture.](media/screenx-vs-seamless-field.jpg)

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
| Streaming or recording for others (Twitch, YouTube, Discord) | Color Format NV12, Color Space Rec. 709 | Seamless or ScreenX-style | Steps aside by itself |
| Playing on your own HDR monitor through OBS | P010, Rec. 2100 (PQ); FPS 120 with a capture card | Seamless or ScreenX-style | A Display preset, Paper White matched to OBS |
| Recording in HDR | P010, Rec. 2100 (PQ); an HEVC or AV1 encoder | Any | As above |
| Competitive games | – | Subtle | – |
| Cinematic and story games | – | Seamless | – |
| Retro 4:3 games | A Crop/Pad filter: 240 px each side at 1080p, 320 at 1440p, 480 at 2160p | Bias lighting | – |
| Consoles with a capture card | See the [capture card guide](capture-cards.md) | Any | Console HDR off |

Sharing HDR footage on Discord or as screenshots has its own pitfalls; see
[Sharing](hdr-guide.md#sharing-discord-screenshots-and-streams).

## Settings from other players

The [Share your settings](https://github.com/wajihrsiddiqui/ambient-edge-blur/issues/1) thread collects setups that
work well on other monitors, consoles and capture cards. If yours isn't covered above, look there first, and if
you've found something good, add it.
