# Publishing Crawl to the CardputerZero App Store

These steps follow M5Stack's [CardputerZero-AppBuilder](https://github.com/m5stack/CardputerZero-AppBuilder) docs and the store's metadata policy in [CardputerZero/packages](https://github.com/CardputerZero/packages), the same process used for nethack-cz.

## How the store works

- Every store app is a regular **arm64 `.deb`**. The store app installs it with apt.
- The launcher (APPLaunch) finds apps by their `.desktop` file in `/usr/share/APPLaunch/applications/`. Icons go in `/usr/share/APPLaunch/share/images/` (100×100 PNG).
- Apps must not run as root. This package has no services.
- The listing comes from the `store` section of `app-builder.json`. You publish with M5Stack's `czdev` CLI.
- Package names are first come, first served by GitHub login.
- **First release:** a maintainer merges it by hand after you post a short video of the app running on a real device in the PR comments. Later version bumps merge automatically once validation passes.

## What this repo already has

| Requirement | Where | Status |
|---|---|---|
| arm64 `.deb` with a `.desktop` file | `make deb` → `build/crawl-cz_1.1.0_arm64.deb` | done |
| No root services | none shipped | done |
| Real `Maintainer` | `packaging/build-deb.sh` (`MAINTAINER=` to override) | done, set to your GitHub noreply address |
| `store.summary` ≤ 80 chars | 63 chars | done |
| `store.categories` | `Games` | done |
| `store.screenshots`: 1–6 PNGs, 320×170, under `screenshots/` | 6 frames captured from the app | done |
| `store.icon`: square PNG, 128–512 px | `assets/icon-256.png` | done |
| `store.license` (SPDX) | `MIT` (the app; Crawl comes from Debian under GPL-2.0+) | done |
| `store.share_code`: 4 chars, unique | `DCSS` | check that it's free when you publish |
| Store title unique | `Crawl` | check that it's free when you publish |
| `store.permissions` | all false (Crawl plays offline) | done |
| `store.locales` | zh-CN, ja | done |
| `store.source_repo` | `https://github.com/T0-M/crawl-cz` | done |

## Licensing checklist

- The `.deb` contains only this app (MIT), libvterm (MIT) and font glyphs (public domain). Their notices are in `/usr/share/doc/crawl-cz/copyright`.
- Crawl (GPL-2.0-or-later) is **not** bundled. It's a `Depends: crawl` from Debian, which provides its source and notices. Because of that, no GPL source offer is needed for this package.
- The listing says "unofficial" and "not affiliated with the Crawl dev team" so it isn't mistaken for an official release.
- If you ever bundle or patch Crawl itself in this package, you must then ship its license and copyright notices and publish the complete corresponding source for that exact version.

## Steps

1. **Test on the device.**
   ```sh
   scp build/crawl-cz_1.1.0_arm64.deb pi@<device-ip>:/tmp/
   ssh pi@<device-ip> "sudo apt install -y /tmp/crawl-cz_1.1.0_arm64.deb"
   ```
   `apt` pulls in `crawl`. Crawl then shows up in the launcher. Check the arrows, Tab auto-fight, Fn+Tab zoom, hold Esc → Save and exit, and resuming the saved game.
2. **Record a short video** of it running on the device for the first-release PR.
3. **Get `czdev`:**
   ```sh
   git clone https://github.com/CardputerZero/CardputerZero-AppBuilder.git
   ~/CardputerZero-AppBuilder/czdev login
   ```
4. **Publish** from this repo's root:
   ```sh
   ~/CardputerZero-AppBuilder/czdev publish --deb build/crawl-cz_1.1.0_arm64.deb
   ```
5. **Post the video** as a comment on the PR it opens. After a maintainer merges it, users can find the app by searching or with share code `DCSS`.

## Updating later

Bump `VERSION` (in the `Makefile`) and `version` (in `app-builder.json`), run `make deb`, then `czdev publish --deb build/crawl-cz_<new>_arm64.deb`.
