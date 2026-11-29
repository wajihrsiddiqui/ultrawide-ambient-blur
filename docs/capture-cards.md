# Consoles and capture cards

[← Back to the README](../README.md)

This is the setup Ambient Edge Blur was made for: a console that only outputs 16:9, played through a capture card on
an ultrawide monitor, where the glow replaces the black bars (and, on an OLED, keeps the sides from sitting dark while
the middle wears; see [Why it exists](../README.md#why-it-exists)). This guide was written with a **Nintendo Switch 2**
and an **Elgato 4K S** on a 3440×1440 HDR OLED. Other consoles and cards work the same way, though menu names differ.

## The short version

| Where | Setting | Value |
|---|---|---|
| Console | Output resolution | 1440p if offered (it fills a 1440p canvas pixel for pixel), otherwise 4K |
| Console | RGB range | **Full** (see [colour range](#colour-range-the-usual-cause-of-a-washed-out-picture)) |
| Console | HDR | Off, if you want SDR to HDR to make the HDR |
| OBS source | Resolution/FPS Type | Custom: the console's resolution, FPS **60** |
| OBS source | Video Format | NV12 |
| OBS source | Color Space / Color Range | Rec. 709 / Limited |
| OBS source | Buffering | Disable (less delay) |
| OBS | *Settings → Video* → FPS | **120**, if you play through OBS (see [smooth motion](#smooth-motion)) |

## Add the capture card

*Sources* → **+** → *Video Capture Device* → choose your card, then right-click it → *Transform → Fit to screen*.

Close the card's own app (for example Elgato Studio) before you open OBS. Only one program can use a capture card at a
time; otherwise OBS shows nothing and its log says *Insufficient system resources*.

## Colour range: the usual cause of a washed-out picture

Over HDMI, consoles send either *limited* range (16–235) or *full* range (0–255). Some capture cards, including the
Elgato 4K S, treat everything they receive as full range. With the console set to Limited, the range gets squeezed
twice: on the 4K S, black came out at 6% grey and white at 92%, and the whole picture looked flat and muddy.

Set the console's RGB range to **Full** and leave OBS's *Color Range* on **Limited**. If shadows then look crushed,
your card behaves differently, so switch the console back to Limited.

## HDR from the console

- **Console HDR off (recommended):** the card always receives SDR, and SDR to HDR does the conversion using your own
  Peak Brightness and Paper White.
- **Console HDR on:** set the source's *Video Format* to **P010** and *Color Space* to **Rec. 2100 (PQ)**. SDR to HDR
  then sees HDR input and steps aside. The Elgato 4K S captures 10-bit only up to 1920×1080 at 60 fps.

These settings don't follow the console automatically. If the picture suddenly looks washed out or too dark, check
that they still match what the console is sending.

## Resolution and sharpness

Capture at the canvas height. On a 3440×1440 canvas, a 2560×1440 capture fills the height exactly with no scaling,
which gives the sharpest picture. A 4K capture also works, but OBS then has to scale it down.

## Playing through OBS

To play on your ultrawide with the glow, show OBS's output full screen:

1. Right-click the preview → *Open Preview Projector* → your monitor. Press Esc to close it.
2. *Settings → General → Projectors* → tick **Hide cursor over projectors**.
3. **Hear the game:** *Edit → Advanced Audio Properties* → on your capture card's row, set *Audio Monitoring* to
   **Monitoring Enabled**.
4. **Delay:** this adds a little delay compared with the card's passthrough. That's fine for most games; play
   competitive games through passthrough.

### Smooth motion

Set OBS to **120 fps** (*Settings → Video* → *FPS* → *Integer FPS Value* → 120). Keep the capture card at **60**:
choose 60 in its FPS setting rather than *Match Output FPS*.

Capture-card frames arrive a few milliseconds early or late. At 60 fps, OBS checks for a new frame exactly once per
frame, so now and then it shows one frame twice and skips the next, which looks like stutter. At 120 fps it checks
twice per frame and never skips one. 120 also divides evenly into 120 Hz and 240 Hz monitors.

## 4:3 games

Classic games often have black bars inside the 16:9 picture, which would turn the glow black. Add a **Crop/Pad**
filter to the capture source, above SDR to HDR. At 1440p, a full-height 4:3 picture needs **320** on the left and on
the right; adjust until the bars are gone, then press Ctrl+F again. The glow fills the wider sides automatically.

## Overlays

- Keep the capture source as the bottom source, with nothing solid underneath it.
- Put overlays above it, either fully inside the side areas or fully inside the picture. An overlay sitting across the
  picture's edge fades along with that edge.
