#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
version=${1:?pass X.Y.Z}
[[ $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]] || exit 2
[[ $(dpkg --print-architecture) == amd64 ]]
umask 022
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1797465600}
make clean
make -j"${JOBS:-4}" CFLAGS="-DCEREBRUM_VERSION='\"$version\"'"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
pkg=$tmp/engine
mkdir -p "$pkg/DEBIAN" "$pkg/usr/share/doc/cerebrum-engine" "$tmp/out" dist
install -Dm755 cerebrum "$pkg/usr/bin/cerebrum"
install -m644 AUTHORS LICENSE NOTICE "$pkg/usr/share/doc/cerebrum-engine/"
gzip -9nc CHANGELOG.md > "$pkg/usr/share/doc/cerebrum-engine/changelog.gz"
cp NOTICE "$pkg/usr/share/doc/cerebrum-engine/copyright"
cat >"$pkg/DEBIAN/control" <<CONTROL
Package: cerebrum-engine
Version: $version
Architecture: amd64
Section: games
Priority: optional
Maintainer: Cerebrum contributors <cerebrum@localhost.invalid>
Depends: libc6 (>= 2.34)
Installed-Size: $(du -sk "$pkg/usr" | cut -f1)
Description: Cerebrum UCI chess engine with embedded NNUE
CONTROL
dpkg-deb --root-owner-group -Zxz -z2 --build "$pkg" "$tmp/out/cerebrum-engine_${version}_amd64.deb"
sh gui/build-deb.sh ./cerebrum "$tmp/out" "$version"
(cd "$tmp/out" && sha256sum *.deb >SHA256SUMS)
mv "$tmp/out/"* dist/
