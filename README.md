<p align="center"><img src="docs/img/icon-128.png" width="96" alt="Crawl for CardputerZero icon"></p>

# Crawl for CardputerZero

An unofficial full-screen front end for **Dungeon Crawl Stone Soup** on the M5Stack CardputerZero (320×170 screen, 46-key keyboard).

It runs Debian's console Crawl package (`crawl`, `/usr/games/crawl`) in a real **80×24** terminal, the size Crawl's console version needs, and draws it straight to the framebuffer. Crawl itself is not part of this app. See [Licensing](#licensing).

| View | Map | Beside the map |
|---|---|---|
| Fit | 4×7 px | the whole 80×24 screen (320×168) |
| Medium | 5×8 px, full 33×17 map | the full stats panel, with the 4 newest message lines below |
| Large | 6×10 px, full map, fills the height | squeezed stats and the newest messages, word-wrapped |
| Extra large | 8×13 px, 12 rows around you | HP, MP, AC, EV, SH, XL, stats, place and visible monsters, with 2 message lines below |

Press **Fn+Tab** to cycle through the views. Plain Tab is Crawl's auto-fight. Full-screen menus and text, such as the inventory, character creation, help and the death screen, are shown on their own in the current zoom font, with long lines word-wrapped. If a menu is still too tall, **Fn+K / Fn+L** scroll it, and a bar on the right shows where you are.

## Screenshots

These are real frames from one game, captured at the device's 320×170 resolution and shown at 2× size.

| Menu | Fit (whole 80×24 screen) |
|---|---|
| <img src="docs/img/menu@2x.png" width="400" alt="Main menu"> | <img src="docs/img/fit@2x.png" width="400" alt="Fit view"> |
| **Medium** | **Large** |
| <img src="docs/img/medium@2x.png" width="400" alt="Medium view"> | <img src="docs/img/large@2x.png" width="400" alt="Large view"> |
| **Extra large** | **Inventory, Medium** |
| <img src="docs/img/xl@2x.png" width="400" alt="Extra large view"> | <img src="docs/img/inventory@2x.png" width="400" alt="Inventory at Medium zoom"> |

## Keys

| Key | Does |
|---|---|
| Fn + F / Z / X / C | arrows ↑ ← ↓ →: move (sent as real arrow keys) |
| `y u b n` | move diagonally (`h j k l` work too) |
| Shift + arrow | run (`K H J L`) |
| Tab | auto-fight the nearest monster |
| `o` | auto-explore |
| Fn + Tab | zoom: Fit / Medium / Large / Extra large |
| Fn + K / L / N / M | Page Up / Page Down / Home / End. In a zoomed menu that doesn't fit, Fn + K / L scroll it |
| Hold Esc (1.2 s) | pause menu: resume, zoom, save and exit |
| Ctrl + key | control characters, e.g. `Ctrl+F` (find) |
| Alt + key | Meta (sent as an Esc prefix) |
| Sym + key | the symbols printed on the keys |

On the main menu, **F / X** move the selection without Fn. Z and C work too. Crawl's own help is on `?`.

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
sudo apt install build-essential dpkg-dev
make                 # -> build/crawl-cz
make deb             # -> build/crawl-cz_<version>_arm64.deb
sudo apt install ./build/crawl-cz_<version>_arm64.deb
```

To cross-build on x86-64: `sudo apt install gcc-aarch64-linux-gnu`, then `make CC=aarch64-linux-gnu-gcc deb`.

For testing without a device, `CZ_HEADLESS=1` skips the framebuffer, and `CZ_SCRIPT` drives the app, for example `CZ_SCRIPT="key enter; wait 5000; key zoom; snap /tmp/a.ppm; quit"`. `CZ_CRAWL` points at a different Crawl binary or wrapper script.

## Licensing

- **This app** (everything in this repository) is MIT. It includes [libvterm](https://www.leonerd.org.uk/code/libvterm/) (MIT) and glyphs from the X11 misc-fixed fonts (public domain). See `LICENSE` and `packaging/copyright`.
- **Dungeon Crawl Stone Soup** is © 1997–2025 Linley Henzell, the dev team and contributors, under the GNU GPL version 2 or later. It is **not** included in this package. Debian distributes it as the `crawl` package, which also carries its source and notices. This app starts it as a separate program in a pseudo-terminal and does not modify it.
- This is an unofficial port. It is not affiliated with or endorsed by the Crawl development team.
