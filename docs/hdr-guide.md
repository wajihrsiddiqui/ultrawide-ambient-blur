# HDR setup and tuning

[← Back to the README](../README.md)

This guide covers OBS's HDR output, the **SDR to HDR (Inverse Tone Mapping)** filter, and how to share HDR footage
without it looking blown out.

## How the pieces fit

- OBS can mix its canvas in HDR (Rec. 2100 PQ). Everything in the scene is then blended in linear light, with room
  above SDR white for highlights.
- SDR sources, such as overlays, most games and consoles in SDR mode, appear at OBS's **SDR White Level**.
- **SDR to HDR** goes further for one source. Shadows and mid-tones stay at **Paper White**, and highlights rise
  smoothly up to **Peak Brightness**.
- **Ambient Edge Blur** keeps whatever it receives, so HDR highlights stay HDR in the glow.

## 1. Turn on HDR in Windows and OBS

1. **Windows:** *Settings → System → Display → HDR* → turn on **Use HDR** for the monitor you watch OBS on.
2. **OBS:** *Settings → Advanced → Video*:

   | Setting | Value | Why |
   |---|---|---|
   | Color Format | **P010** (10-bit, 4:2:0, 2 planes) | HDR needs 10 bits. With the default NV12, OBS's canvas is 8-bit, so anything brighter than SDR white is clipped. |
   | Color Space | **Rec. 2100 (PQ)** | Switches OBS's output to HDR. |
   | Color Range | **Limited** | The video standard; players expect it. |
   | SDR White Level | **Same as Paper White**, e.g. 300 | Brightness of your other SDR sources, such as overlays. |
   | HDR Nominal Peak Level | **Same as Peak Brightness** | Written into your recordings' HDR information. |

## 2. Add the filter

Right-click your game source → *Filters* → **+** under *Effect Filters* → **SDR to HDR (Inverse Tone Mapping)**. If
the source has other filters, keep this one at the bottom of the list, so it runs last.

## 3. Tune it

### Peak Brightness: what your display can do

Set this to your display's peak brightness in the HDR mode you use. OBS records what your monitor reports: open
*Help → Log Files → View Current Log*, find your monitor's name near the top, and read the `max` value on its
`nit_range` line. For example, `nit_range=[min=0.005000, max=450.000000, ...]` means 450 nits.

### Paper White: how bright everything else is

Paper White sets the brightness of everything that isn't a highlight. Set these three to the same value:

- **Paper White** in the filter
- **SDR White Level** in OBS (*Settings → Advanced → Video*)
- **SDR content brightness** in Windows (*Settings → System → Display → HDR*). The slider runs from 80 nits at 0 to
  480 nits at 100, in steps of 4 nits, so 55 is about 300 nits.

When they match, the game, your overlays and your desktop all share one brightness, and screen captures convert the
picture correctly (see [Sharing](#sharing-discord-screenshots-and-streams)). 300 is a good starting point.

### How much highlight boost

The boost is the gap between Peak Brightness and Paper White.

- **Peak above Paper White** lifts the brightest parts of the picture. For example, Paper White 300 with Peak 450 on
  a 450-nit OLED looks close to native HDR.
- **Peak equal to Paper White** turns the boost off. The filter then just shows the SDR picture at that brightness.
- If HUD text, subtitles or menus glare, or smooth bright skies show banding, lower Peak Brightness. Stretching an
  8-bit picture a long way can reveal its steps.

### What the status line means

| Status | Meaning |
|---|---|
| *Expanding SDR to HDR: …* | Working. |
| *OBS is outputting SDR …* | OBS's Color Space is Rec. 709, so the filter leaves the picture alone. See step 1. |
| *OBS is drawing this source through an SDR intermediate texture …* | See [cropping and scaling](#cropping-and-scaling). |
| *The source is already HDR …* | The source sends HDR itself, so the filter steps aside. |
| *Peak Brightness is not above Paper White …* | No highlight boost; see above. |
| *OBS's SDR White Level is … and Paper White is …* | They differ; set them to the same value. |

## 4. Watch it in HDR

OBS's preview and projectors show HDR when Windows HDR is on for that display. Otherwise OBS shows an SDR version, and
your recording is still HDR. For a full-screen view, right-click the preview → *Open Preview Projector* → your
monitor. Press Esc to close it.

## 5. Record in HDR

In *Settings → Output*, set *Output Mode* to **Advanced**. On the *Recording* tab:

- **Recording Format:** Hybrid MP4 or Matroska (MKV).
- **Video Encoder:** an HEVC or AV1 encoder, for example **NVIDIA NVENC HEVC** with Profile **main10**, or
  **NVIDIA NVENC AV1**. OBS's H.264 encoders can't record Rec. 2100.
- **Quality:** for high-quality local recordings, start with Rate Control **CQP**, CQ Level 18–20, Preset **P5** and
  Tuning **High Quality**.

## Sharing: Discord, screenshots and streams

Most ways of sharing are SDR, so how they convert your HDR picture matters.

- **Discord screen share and the Snipping Tool:** Windows converts your HDR screen to SDR and treats your SDR content
  brightness as pure white. If Paper White is higher, everything comes out too bright and clipped. Match the three
  values, as described in [Paper White](#paper-white-how-bright-everything-else-is). Highlights above Paper White still
  clip in the capture; set Peak Brightness equal to Paper White if you want the capture to match exactly.
- **Streaming from OBS:** most platforms and viewers are SDR, and only some (such as YouTube) accept HDR. Make a
  second OBS profile (*Profile → Duplicate*) with Color Format **NV12** and Color Space **Rec. 709**, and switch to it
  before going live. SDR to HDR steps aside by itself, and the glow keeps working.
- **OBS's own screenshots:** with OBS in HDR, screenshots are saved as HDR `.jxr` files. They look right in Windows
  Photos on an HDR display, but most websites and apps can't show them.

## Cropping and scaling

OBS draws a source through an 8-bit SDR texture when its scene item is cropped (Alt-drag or *Edit Transform*), uses
*Scale Filtering*, or uses a blending mode other than Normal. HDR can't survive that, so SDR to HDR passes the picture
through and shows a warning. To keep HDR:

- crop with a **Crop/Pad** filter placed above SDR to HDR, instead of cropping the item,
- leave *Scale Filtering* on **Disable**, and
- leave *Blending Mode* on **Normal**.
