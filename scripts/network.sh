#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
read -r hash net <network.sha256
if [ -f "$net" ]; then exec sha256sum -c network.sha256; fi
tmp=$(mktemp "$net.tmp.XXXXXX")
trap 'rm -f "$tmp"' EXIT
for url in "https://raw.githubusercontent.com/official-stockfish/networks/master/$net" \
           "https://tests.stockfishchess.org/api/nn/$net" \
           "https://raw.githubusercontent.com/sugishun-tech/cerebrum/2394d8bb71114687047b249b6c8ba1c391ac5767/$net"; do
    if curl -fsSL --retry 2 --connect-timeout 20 --max-time 240 "$url" -o "$tmp" &&
       printf '%s  %s\n' "$hash" "$tmp" | sha256sum -c -; then
        mv "$tmp" "$net"
        exit 0
    fi
done
echo "Failed to obtain verified $net" >&2
exit 1
