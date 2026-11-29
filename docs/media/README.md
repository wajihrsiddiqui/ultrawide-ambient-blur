# Media

Images used by the README and guides live in this folder.

| File | Status | Use |
|---|---|---|
| `banner.png` | included | Top of the README. An illustration at 1280×640, which also suits GitHub's social preview. |
| `before-after.jpg` | included | Below the banner: black bars above, the default look below. |
| `screenx-vs-seamless-forest.jpg`, `screenx-vs-seamless-field.jpg` | included | [Recommended settings](../presets.md#screenx-style-or-seamless): the default look above, the Seamless preset below. |
| `demo.gif` | add your own | A short loop (5–10 s) showing the glow following movement. Keep it under about 10 MB. The README has a commented-out slot for it. |
| `settings.png` | add your own | The filter's settings window, to show the options. |

## Adding them

1. Put the file in this folder with the name above.
2. In the top-level `README.md`, find the comment that starts with `MEDIA:` and remove the `<!--` and `-->` lines
   around the image tag, or copy the tag for a new image.
3. Write `alt` text that describes what the image shows.

## Where the screenshots come from

The game screenshots are Nintendo Switch 2 gameplay, captured at 2560×1440. They were rendered
onto a 3440×1440 canvas through the 1.0.0 release build with `aeb-preview` (see *Building from source* in the
README), then scaled to half size. The game's images belong to their owners and aren't covered by this project's
license.

## Videos

GitHub only plays a video inline when you upload it through its own editor. Open `README.md` on github.com, click the
pencil to edit, and drag the video into the text. GitHub uploads it and inserts a link that plays in place. A video
committed to this folder shows up only as a download link, so use GIFs or images for anything you commit.

## Social preview

To show the banner when you share the repository link (on your portfolio, Discord, X and so on), open the
repository's *Settings → General → Social preview → Edit → Upload an image* and choose `banner.png`.

## Capturing screenshots

Take screenshots with OBS outputting SDR, or with matching white levels (see the
[HDR guide](../hdr-guide.md#sharing-discord-screenshots-and-streams)), so they look right on every screen.
