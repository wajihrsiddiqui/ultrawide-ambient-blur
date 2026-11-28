# Troubleshooting

[← Back to the README](../README.md)

Each filter shows a status line at the top of its settings. Start there: it usually names the problem.

## The filters don't appear in OBS

- **Check the folder.** The file must be at
  `C:\ProgramData\obs-studio\plugins\ambient-edge-blur\ambient-edge-blur.dll`. A common slip is an extra folder level
  from *Extract All*, such as `plugins\ambient-edge-blur-1.0.0-windows-x64\ambient-edge-blur\…`.
- **Check your OBS version.** The release needs OBS Studio 33 or newer. For older versions,
  [build from source](../README.md#building-from-source).
- **Smart App Control.** The plugin isn't code-signed, so Windows blocks it while Smart App Control is on.
- **Visual C++ runtime.** If the log says the plugin couldn't load, install the latest *Microsoft Visual C++
  Redistributable (x64)* from Microsoft.
- **Read the log.** *Help → Log Files → View Current Log*. When the plugin loads, the log shows a line starting with
  `[ambient-edge-blur] version`.

## There's no glow

- The filter has to be on the **scene**, not on the game source. If it's on a source, its status line says so.
- Something solid under the game, such as a background image or colour source, covers the glow. Hide or remove it.
- Check that **Source to Extend** names your game.
- **Blur Spread** of 0, or **Glow Brightness** of 0%, switches the glow off.

## The glow is black or the wrong colour

The picture probably has its own black bars, as 4:3 games and letterboxed video do. Crop them with a **Crop/Pad**
filter on the source; see [4:3 games](capture-cards.md#43-games).

## The picture looks washed out, grey or muddy

- **Capture cards:** usually a colour-range mismatch; see
  [colour range](capture-cards.md#colour-range-the-usual-cause-of-a-washed-out-picture).
- **Console HDR:** the console sends HDR while OBS reads the card as SDR; see
  [HDR from the console](capture-cards.md#hdr-from-the-console).
- **Shared or captured footage looks blown out:** see
  [Sharing](hdr-guide.md#sharing-discord-screenshots-and-streams).

## Whites look too bright

SDR to HDR raises full white to Peak Brightness. Lower Peak Brightness, or raise Paper White so the gap between them
is smaller. See [How much highlight boost](hdr-guide.md#how-much-highlight-boost).

## HDR doesn't seem to do anything

- OBS has to output HDR: *Settings → Advanced → Video* → Color Format **P010**, Color Space **Rec. 2100 (PQ)**.
- To *see* HDR in OBS's preview, Windows HDR must be on for that monitor.
- If the status line mentions an *SDR intermediate texture*, see
  [cropping and scaling](hdr-guide.md#cropping-and-scaling).

## Stutter or skipped frames with a capture card

Set OBS to 120 fps and keep the capture card at 60; see [smooth motion](capture-cards.md#smooth-motion). Turn on
*Diagnostics → Measure GPU time* to confirm the filter itself is cheap: it reports its GPU time in the settings and in
the OBS log.

## No sound when playing through OBS

*Edit → Advanced Audio Properties* → on your capture card's row, set *Audio Monitoring* to **Monitoring Enabled**.

## Still stuck?

[Open an issue](https://github.com/wajihrsiddiqui/ultrawide-ambient-blur/issues/new/choose). The form asks for your
OBS version, settings and a log link (*Help → Log Files → Upload Current Log File*).
