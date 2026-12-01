# Tiles mode prototype

This is a feasibility prototype, not part of the app yet. The console build on `main` is unchanged.

## How it works

Debian's `crawl-tiles` is an SDL2/OpenGL program with a minimum window size of about 440×460, so it can't draw to the 320×170 screen directly. The prototype runs it in a virtual X display (`Xvfb`) at **1280×680** (exactly 4× the screen) with large fonts (`crawlrc-tiles`). The app would then capture that frame and compose each zoom view from pieces of it:

| View | Map tiles on screen | What's shown |
|---|---|---|
| Fit | 8 px | the whole crawl-tiles window scaled to 1/4 |
| Medium | 13 px | your whole line of sight, with stats lines stacked on the right and the 2 newest messages |
| Large | 19 px | about 17×9 squares, HP/MP top right, 2 messages |
| Extra large | 32 px (native tile art) | about 10×5 squares, HP/MP, 1 message |

Crawl caps its own zoom so your whole line of sight always fits, and that's why the bigger views are crops made by the front end instead of Crawl's own zoom. Stats text is crawl-tiles' own rendering, cut into line bands and scaled to about 8 px tall.

Files:
- `crawlrc-tiles`: options for the virtual window
- `capture.sh RC OUT W H`: starts Xvfb and crawl-tiles, plays a few turns with xdotool, saves frames
- `compose.py SRC.png OUTDIR`: builds the four 320×170 views from a 1280×680 frame
- `img/`: the results, from a real 0.28 game

## What a real implementation needs

- Runtime dependencies `crawl-tiles`, `xvfb` and Mesa (software OpenGL via llvmpipe). That's about 25 MB on top of the console version.
- Frame capture from Xvfb (XShm, about 10–15 fps is enough) and key injection with XTest. Fn+Tab cycles the views, and every other key passes through as it does now.
- Positions of the sidebar lines and the player, read from the frame. This prototype hard-codes them for one font size.
- Memory: crawl-tiles used about 210 MB RSS here (x86-64, llvmpipe), plus 20 MB for Xvfb. It still needs testing on the device.

## Licensing

The tile art comes from Debian's `crawl-tiles-data` package and is installed as a dependency, so this package still ships no Crawl code or art. Most tiles are CC0. Some older ones have unclear licensing, but Debian distributes them as part of the GPL-2.0+ game. The screenshots in the store listing would show that art. Displaying it is fine, but those screenshots should credit "tiles from Dungeon Crawl Stone Soup (CC0/GPL)".
