<p align="center"><img src="docs/img/icon-128.png" width="96" alt="Crawl for CardputerZero icon"></p>

# Crawl for CardputerZero

An unofficial full-screen front end for **Dungeon Crawl Stone Soup** on the M5Stack CardputerZero (320×170 screen, 46-key keyboard).

It runs Debian's console Crawl package (`crawl`, `/usr/games/crawl`) in a real **80×24** terminal, the size Crawl's console version needs, and draws it straight to the framebuffer. Crawl itself is not part of this app. See [Licensing](#licensing).

| View | Map | Beside the map |
|---|---|---|
| Fit | 4×7 px | the whole 80×24 screen (320×168) |
| Medium | 5×8 px, full 33×17 map | the full stats panel, with the 4 newest message lines below |
| Large | 6×10 px, full map, fills the height | squeezed stats and the newest messages, word-wrapped, in 5×8 text |
| Extra large | 8×13 px, 11×29 squares around you | HP, MP, AC, EV, SH, XL, stats, place and visible monsters, with 2 message lines below, all in 6×10 text |

There are two ways to play, both from the app's menu:

- **Play Crawl** runs the console version described below. It's fast and starts instantly.
- **Play with tiles** runs Debian's graphical `crawl-tiles` in a hidden virtual display and shows it on the Cardputer. See [Tiles mode](#tiles-mode).

**Hold Tab** (about half a second) to cycle through the views. A quick tap of Tab is still Crawl's auto-fight, and Fn+Tab also zooms. Full-screen menus and text, such as the inventory, character creation, help and the death screen, are shown on their own in the current zoom font, with long lines word-wrapped. If a menu is still too tall, **Fn+K / Fn+L** scroll it, and a bar on the right shows where you are.

## Screenshots

These are real frames from one game, captured at the device's 320×170 resolution and shown at 2× size.

| Menu | Fit (whole 80×24 screen) |
|---|---|
| <img src="docs/img/menu@2x.png" width="400" alt="Main menu"> | <img src="docs/img/fit@2x.png" width="400" alt="Fit view"> |
| **Medium** | **Large** |
| <img src="docs/img/medium@2x.png" width="400" alt="Medium view"> | <img src="docs/img/large@2x.png" width="400" alt="Large view"> |
| **Extra large** | **Inventory, Medium** |
| <img src="docs/img/xl@2x.png" width="400" alt="Extra large view"> | <img src="docs/img/inventory@2x.png" width="400" alt="Inventory at Medium zoom"> |

## Tiles mode

crawl-tiles won't open a window as small as 320×170, so the app runs it in a private `Xvfb` display at 1280×680 (4× the screen) with large fonts. It captures that frame about 14 times a second and builds each view from it. Keys are sent with XTest.

| View | Map tiles | Shows |
|---|---|---|
| Fit | 8 px | the whole crawl-tiles window at 1/4 size |
| Medium | 13 px | your whole line of sight, stats stacked on the right, 3 message lines |
| Large | 19 px | about 17×9 squares, HP/MP, 3 message lines |
| Extra large | 32 px (the original art) | about 10×5 squares, HP/MP, 2 message lines |

In the zoomed views, messages are read from Crawl's message area one character at a time. Lines that Crawl wrapped are joined and re-wrapped to the screen width, so each message reads as normal text. For older messages, press Ctrl+P (Crawl's message log).

Menus and pop-ups (inventory, character creation, help) are zoomed on their own. If one is taller than the screen, Fn+K / Fn+L scroll it. Keys work as they do in the console version. Saves are shared, so you can start a game in one mode and continue it in the other.

Tiles mode needs `crawl-tiles` and `xvfb`, which the Store installs as recommended packages, about 25 MB more. It uses software OpenGL and roughly 230 MB of memory, so it starts more slowly and responds more slowly than the console version.

## Keys

| Key | Does |
|---|---|
| Fn + F / Z / X / C | arrows ↑ ← ↓ →: move (sent as real arrow keys) |
| `y u b n` | move diagonally (`h j k l` work too) |
| Shift + arrow | run (`K H J L`) |
| Tab (tap) | auto-fight the nearest monster |
| `o` | auto-explore |
| Hold Tab, or Fn + Tab | zoom: Fit / Medium / Large / Extra large |
| Fn + K / L / N / M | Page Up / Page Down / Home / End. In a zoomed menu that doesn't fit, Fn + K / L scroll it |
| Hold Esc (1.2 s) | pause menu: resume, zoom, keys & help, save and exit |
| Ctrl + key | control characters, e.g. `Ctrl+F` (find) |
| Alt + key | Meta (sent as an Esc prefix) |
| Sym + key | the symbols printed on the keys |

To see exactly what your keyboard sends, start the app with `CZ_KEYLOG=/tmp/keys.txt crawl-cz`. Every raw key code is written to that file.

On the main menu, **F / X** move the selection without Fn. Z and C work too. Crawl's own help is on `?`.

**Keys & help** (on the main menu, and in the hold-Esc pause menu while playing) lists the app's keys and Crawl's most-used commands. F / X scroll it, Fn+K / L or Space page through it, and Esc or Enter goes back.

The launcher shows the app as **DCSS**.

When a game starts, the start menu, species and background choice and Crawl's help pages are shown in a larger font even in the Fit view, until the map appears. Tables keep their columns, and Crawl's 80-column prose is re-wrapped to the screen width. Long pages scroll with **Up / Down** (Fn+F / Fn+X) and Fn+K / Fn+L. On menus with a highlighted choice, Up / Down still move the choice, and the view follows it. The zoomed views use the same layout for all full-screen text.

Since 1.5.0 the package depends on `crawl-tiles`, `xvfb` and the X libraries, so installing it with `apt` (as the App Store does) brings in everything for both modes. If they're still missing (for example after a plain `dpkg -i`; then run `sudo apt -f install`), choosing them offers to install them. Launchers that run apps with the "no new privileges" flag block `sudo`, so in that case the app explains how to install them instead. The app runs `apt-get update` and `apt-get install` (with `sudo` when not root) in its terminal view, so you can watch the progress and type a password if one is asked for. When it finishes, press any key and the game starts. The tiles install needs `crawl-tiles`, `xvfb`, `libx11-6`, `libxext6` and `libxtst6`.

The Sym layer is read from `/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map`, the same file the launcher uses. A built-in copy is used if that file is missing.

## Installing

Install Crawl from the CardputerZero App Store. The Store installs the app with `apt-get`, which also fetches Debian's `crawl` package, so the Cardputer needs to be online while it installs. After that, Crawl plays fully offline.

The Crawl version comes from your device's Debian release. The current CardputerZero image runs Debian 13 (trixie), which has **Crawl 0.28.0**. For the current **0.33.1**, enable trixie-backports and run `sudo apt install -t trixie-backports crawl`. Run `/usr/games/crawl -version` to check yours.

To install from a `.deb` yourself, use `sudo apt install ./crawl-cz_*.deb` rather than `dpkg -i`, so apt fetches `crawl` too.

## Games and options

- Games are saved in `~/.crawl/saves`. **Save and exit** in the pause menu sends Crawl a hangup signal, which makes it save and quit. You can also save from inside Crawl with `Ctrl+S`.
- Options go in `~/.crawlrc`. See Crawl's `options_guide.txt` in `/usr/share/doc/crawl-common/`.

## Build

On the device, or any arm64 Debian or Ubuntu machine:

```sh
sudo apt install build-essential dpkg-dev libx11-dev libxext-dev libxtst-dev
make                 # -> build/crawl-cz
make deb             # -> build/crawl-cz_<version>_arm64.deb
sudo apt install ./build/crawl-cz_<version>_arm64.deb
```

The X11 headers are needed only at build time. The X libraries are loaded when tiles mode starts, so the console version runs without them. To cross-build on x86-64: `sudo apt install gcc-aarch64-linux-gnu libx11-dev libxext-dev libxtst-dev`, copy `/usr/include/X11` into a separate folder, then `make CC=aarch64-linux-gnu-gcc XINC="-isystem <that folder>" deb`.

For testing without a device, `CZ_HEADLESS=1` skips the framebuffer, and `CZ_SCRIPT` drives the app, for example `CZ_SCRIPT="key enter; wait 5000; key zoom; snap /tmp/a.ppm; quit"`. `CZ_CRAWL` points at a different Crawl binary or wrapper script, and `CZ_AUTOSTART=tiles` starts tiles mode straight away.

## Licensing

- **This app** (everything in this repository) is MIT. It includes [libvterm](https://www.leonerd.org.uk/code/libvterm/) (MIT) and glyphs from the X11 misc-fixed fonts (public domain). See `LICENSE` and `packaging/copyright`.
- **Dungeon Crawl Stone Soup** is © 1997–2025 Linley Henzell, the dev team and contributors, under the GNU GPL version 2 or later. Its tile art is mostly CC0, and Debian distributes the rest with the game. Neither the game nor the art is included in this package. Debian distributes it as the `crawl` package, which also carries its source and notices. This app starts it as a separate program in a pseudo-terminal and does not modify it.
- This is an unofficial port. It is not affiliated with or endorsed by the Crawl development team.
