# How it works

[← Back to the README](../README.md)

A tour of the rendering pipeline, the maths, the build and the tests.

## The pipeline

A filter on a source can only draw inside that source's rectangle, and it doesn't know where its scene item sits.
Ambient Edge Blur is therefore a **scene filter**. It sees the whole canvas and reads the chosen item's live transform
every frame.

```mermaid
flowchart LR
    scene["Scene"] --> find["Find the source<br/>and its transform"]
    find --> content["Render the source alone,<br/>with its own filters"]
    content --> extend["Extend past the edges<br/>(Mirror or Stretch)"]
    extend --> blur["Dual Kawase blur<br/>RGBA16F pyramid"]
    blur --> composite["Composite:<br/>scene over glow"]
    scene --> composite
    composite --> canvas["OBS canvas"]
```

1. **Find the source.** The filter looks up the chosen source by its UUID, including inside groups. It then works out
   which part of the source is visible (the item's crop plus OBS's *Crop to Bounding Box*) and where that part lands
   on the canvas.
2. **Render it alone,** at the size it appears on the canvas, in the scene's colour space. The glow therefore never
   picks up overlays, and it does include the source's own filters, such as SDR to HDR.
3. **Extend and blur.** The first pass samples the content through the inverse transform, extends it past the edges,
   and downsamples it in the same step. Deeper levels keep halving, then everything is upsampled back.
4. **Composite.** OBS renders the scene into the filter's texture. The final pass upsamples the glow to full
   resolution and draws the scene over it in a single step.

## Geometry

OBS places an item with a row-vector matrix that maps content pixels to canvas pixels, and groups compose their
matrix with the item's. The filter inverts that affine map, which gives the shader a direct way from a canvas pixel to
content coordinates. Position, scale, rotation and flips all work through the same map.

OBS computes *Crop to Bounding Box* internally and doesn't expose the result, so the filter reproduces that
calculation, rounding included, from OBS's public getters. Unit tests compare it with known layouts.

Edges that lie on the canvas border have no glow beyond them, so they're never feathered. A full-height 16:9 picture
keeps its top and bottom rows (often the HUD) perfectly sharp.

## Extending the picture

Picture a strip of the content running from its edge (coordinate 0) to the canvas border, a depth *D* beyond.

- **Mirror** samples the content with mirror addressing: a point a distance *d* beyond the edge shows the content a
  distance *d* inside it. The result is continuous at the edge, but it's a reflection, so movement runs the opposite
  way.
- **Stretch** maps the bar onto the strip [0, *b*] next to the edge with its orientation kept. With *b* the Stretch
  Source, a point a distance *d* beyond the edge samples position *b* × (1 − *d*/*D*). The canvas border shows the
  outermost pixels and the inner end of the bar shows the strip's inner boundary, so movement keeps its direction.
  The cost is a seam at the edge, which the blur and the feathering soften and Seam Blend removes. At *b* = 0 every
  point repeats the edge pixel.

No mapping can be both continuous at the edge and keep the direction of movement. Continuity forces position 0 at the
edge, and keeping the direction would then need content from beyond the edge, which doesn't exist. That's why the
filter offers both styles, and Seam Blend.

**Seam Blend** (Stretch only) blends where a mapping can't. Over the first share *s* of the bar, the colour fades
from the picture's edge, continued straight out, to the stretched strip, with weight smoothstep(0, *s*, *d*/*D*) for
the strip. The edge colour is the mean of the outer 5% of the picture along that row (32 samples). Large shapes
continue across the join, while a small bright object at the edge contributes only its share instead of being smeared
across the bar. The continued edge has no movement of its own; it changes colour as the picture's edge does, and the
stretched strip, moving the right way, takes over further out. It's evaluated once per texel of the first pyramid
level and adds about 0.01 ms at 3440×1440.

*D* comes from mapping the four canvas corners into content coordinates. It's exact for upright items and the deepest
point of the bar for rotated ones.

## The blur

The Dual Kawase blur (Marius Bjørge, SIGGRAPH 2015) approximates a very wide Gaussian with a pyramid of half-size
passes. Downsampling uses 5 samples (the centre ×4 plus four diagonals) and upsampling uses 8. Its cost stays almost
flat as the radius grows, because each extra level works on a quarter of the pixels.

*Blur Radius* is defined as twice the standard deviation of the equivalent Gaussian. A variance model of the pyramid
picks the number of levels (at most 10, with the smallest level at least 2 px) and the sample offset that hit that
standard deviation. Every level is stored as RGBA16F in linear light, so HDR highlights survive the blur.

## Compositing

All textures hold premultiplied alpha. For each canvas pixel:

```
glow     = upsampled pyramid × reach × Glow Brightness
reach    = 1 − smoothstep(0, Blur Spread, distance outside the picture)
coverage = smoothstep(0, Edge Feathering, distance inside a feathered edge)   (1 elsewhere)
output   = scene × coverage + glow × (1 − scene.alpha × coverage)
```

Glow Brightness scales the glow everywhere, including under the feathered band, so the picture still fades into a
dimmer glow without a visible step.

## HDR

OBS describes every texture with a colour space: SDR, SDR in 16-bit, or Rec. 709 extended (linear, with values above
1.0 for HDR). The filters ask OBS which space their consumer wants and render in it.

One trap: OBS draws an item through an intermediate texture in the *source's* colour space when the item is cropped,
uses scale filtering or uses a non-default blend mode. For an SDR source carrying SDR to HDR, that texture is 8-bit
SDR, and the highlights would be clipped. SDR to HDR detects this, passes the picture through and warns. Ambient Edge
Blur renders its content the same way OBS does, so the glow always matches what the scene shows.

### SDR to HDR

The curve works in the PQ domain (SMPTE ST 2084), where steps are roughly even to the eye.

1. SDR luminance is placed at Paper White: a value *Y* becomes *Y* × Paper White nits.
2. Up to a knee the curve is the identity. The knee is placed with the rule ITU-R BT.2390 uses for its tone-mapping
   curve, 1.5 × *s* − 0.5 × *p*, where *s* and *p* are the PQ values of Paper White and Peak. It never goes below 18%
   grey, so mid-tones are never touched.
3. From the knee to SDR white, a cubic Hermite segment bends the curve so SDR white lands exactly on Peak, with a
   continuous slope at both ends. Values above SDR white continue along the tangent.
4. The curve is applied to luminance and scaled into RGB as a ratio, which keeps hue and saturation.

The output is linear light relative to OBS's SDR White Level, because OBS itself converts to Rec. 2100 PQ when it
outputs.

## Measuring GPU time without stalling

On Direct3D 11, reading an OBS GPU timer waits until the GPU has finished. The filter therefore keeps its timestamp
queries in a ring six frames deep and reads each one only when its slot comes around again. Measuring never stalls
rendering, and pending queries are discarded if the graphics device is lost.

## Building without an OBS SDK

OBS for Windows ships no headers or import library, so the build makes its own from your installation:

1. It reads `obs.dll`'s version and downloads the matching `libobs` headers (only that folder, cached in `.deps/`).
2. It checks that the headers' API version matches the DLL, and generates `obsconfig.h`.
3. It parses the export table of `obs.dll` (a small PE parser in PowerShell, which also tells functions from data
   exports) and turns it into `obs.lib` with `lib.exe`.
4. It picks OBS 33's plugin layout or the legacy one to match your OBS, and reconfigures itself after an OBS update.

## Tests

- **Unit tests** (5,500+ checks) cover the blur plan, the PQ and SDR to HDR curves (exact peak, untouched mid-tones,
  monotonic, smooth at the knee), and the geometry: inverse maps under rotation and flips, Crop to Bounding Box, bar
  depths and feathering rules.
- **Integration test** (96 checks) starts OBS's own libobs with no window, on Direct3D 11, and loads the plugin
  through OBS's plugin discovery. It renders scenes with a test-pattern source and checks pixels in SDR and HDR:
  tracking, rotation, cropping, spread, feathering, both edge styles, Seam Blend, glow brightness and the HDR
  expansion values. It applies the presets the way OBS's settings window does, measures GPU time with Seam Blend on
  (it must stay under 1 ms), and fails on leaked memory or unexpected errors in the log.
- **`aeb-preview`** isn't a test: it renders a real image through the filter in the same headless OBS. The default
  look and the Seamless preset were tuned with it on 3440×1440 game footage.
- **GitHub Actions** builds every push against OBS's official release download (only `obs.dll` is needed) with the
  Visual Studio 2022 compiler that OBS itself uses, runs the unit tests, and turns version tags into draft releases.

## Presets

Both preset lists are actions rather than settings. Choosing an entry fills in the sliders and then resets the list,
so the list never claims a preset that you've since tweaked. The Display list also enumerates the monitors that
currently run in HDR (DXGI), names them the way Windows does, and offers the peak brightness each one reports.
