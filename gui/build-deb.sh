#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
umask 022
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(dirname "$here")
binary=${1:-"$root/cerebrum"}
dest=${2:-.}
version=${3:-0.8.0}
name=cerebrum-board
[ -x "$binary" ] || { echo 'Build Cerebrum first or pass the executable as argument 1.' >&2; exit 2; }
[ "$(dpkg --print-architecture)" = amd64 ] || { echo 'amd64 required.' >&2; exit 2; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
pkg="$tmp/pkg"
app="$pkg/usr/lib/kifu-chess"
doc="$pkg/usr/share/doc/$name"
mkdir -p "$dest" "$pkg/DEBIAN" "$app/chess" "$doc" "$pkg/usr/bin"
install -m755 "$binary" "$app/cerebrum"
install -m644 "$here"/board.py "$here"/engine.py "$here"/game.py "$here"/kifu.py "$app/"
install -m644 "$here"/chess/*.py "$here"/chess/py.typed "$app/chess/"
install -m644 "$here/README.md" "$here/LICENSE" "$doc/"
gzip -9nc "$root/CHANGELOG.md" > "$doc/changelog.gz"
cat "$here/NOTICE" "$root/NOTICE" > "$doc/copyright"
install -m644 "$root/AUTHORS" "$doc/AUTHORS"
install -Dm644 "$here/kifu-chess.desktop" "$pkg/usr/share/applications/kifu-chess.desktop"
install -Dm644 "$here/kifu-chess.png" "$pkg/usr/share/icons/hicolor/128x128/apps/kifu-chess.png"
cat > "$pkg/usr/bin/kifu-chess" <<'LAUNCH'
#!/bin/sh
exec /usr/bin/python3 -B -E -s /usr/lib/kifu-chess/kifu.py "$@"
LAUNCH
chmod 755 "$pkg/usr/bin/kifu-chess"
cat > "$pkg/DEBIAN/control" <<CONTROL
Package: $name
Version: $version
Architecture: amd64
Section: games
Conflicts: kifu-chess
Replaces: kifu-chess
Priority: optional
Maintainer: Kifu Chess contributors <kifu-chess@localhost.invalid>
Depends: libc6 (>= 2.34), python3 (>= 3.11), python3-pyqt5, python3-pyqt5.qtsvg
Recommends: fonts-noto-cjk
Suggests: stockfish
Installed-Size: $(du -sk "$pkg/usr" | cut -f1)
Description: Japanese desktop chessboard with Cerebrum $version
 Play and review games locally, choose a player or UCI engine for either
 side, reverse the board, undo or redo moves and import PGN and FEN.
CONTROL
(cd "$pkg" && find usr -type f -print0 | LC_ALL=C sort -z | xargs -0 md5sum >DEBIAN/md5sums)
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1797465600}
find "$pkg" -exec touch -d "@$SOURCE_DATE_EPOCH" {} +
dpkg-deb --root-owner-group -Zxz -z2 --build "$pkg" "$dest/${name}_${version}_amd64.deb"
