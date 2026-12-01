#!/usr/bin/env bash
# Build build/crawl-cz_<version>_arm64.deb from build/crawl-cz.
set -euo pipefail
cd "$(dirname "$0")/.."

PKG=crawl-cz
VERSION="${VERSION:-$(python3 -c 'import json;print(json.load(open("app-builder.json"))["version"])')}"
ARCH="${ARCH:-arm64}"
MAINTAINER="${MAINTAINER:-T0-M <86281581+T0-M@users.noreply.github.com>}"
STAGE=build/deb
OUT="build/${PKG}_${VERSION}_${ARCH}.deb"

[[ -x build/crawl-cz ]] || { echo "build/crawl-cz missing: run make first" >&2; exit 1; }

rm -rf "$STAGE"
install -D -m 0755 build/crawl-cz                 "$STAGE/usr/bin/crawl-cz"
install -D -m 0644 packaging/crawl-cz.desktop       "$STAGE/usr/share/APPLaunch/applications/crawl-cz.desktop"
install -D -m 0644 assets/crawl-cz.png              "$STAGE/usr/share/APPLaunch/share/images/crawl-cz.png"
install -D -m 0644 README.md                        "$STAGE/usr/share/doc/$PKG/README.md"
install -D -m 0644 packaging/copyright              "$STAGE/usr/share/doc/$PKG/copyright"
strip --strip-unneeded "$STAGE/usr/bin/crawl-cz" 2>/dev/null || true

SIZE=$(du -sk "$STAGE" | cut -f1)
mkdir -p "$STAGE/DEBIAN"
cat > "$STAGE/DEBIAN/control" <<CTRL
Package: $PKG
Version: $VERSION
Architecture: $ARCH
Maintainer: $MAINTAINER
Installed-Size: $SIZE
Depends: libc6 (>= 2.34), crawl
Recommends: crawl-tiles, xvfb, libxtst6, libxext6, libx11-6
Section: games
Priority: optional
Homepage: https://github.com/T0-M/crawl-cz
Description: Dungeon Crawl Stone Soup for the M5Stack CardputerZero
 Unofficial full-screen front end for the CardputerZero's 320x170 display
 and keyboard. It runs the distribution's console Crawl package (crawl) in
 a true 80x24 terminal. A Fit view shows the whole screen with a 4x7 pixel
 font; Medium, Large and Extra large views enlarge the map and rearrange the
 stats and messages around it. An optional tiles mode runs crawl-tiles in a
 virtual display and shows the graphical version, with the same zoom views.
 Not affiliated with the Crawl dev team.
CTRL

dpkg-deb --root-owner-group --build "$STAGE" "$OUT"
echo "built $OUT"
