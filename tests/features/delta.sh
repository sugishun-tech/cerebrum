#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
src="$here/../../src"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-gcc}" -std=c17 -O3 -DIS_64BIT -ffunction-sections -fdata-sections \
    -Wall -Wextra -I"$src" ${CFLAGS:-} "$here/delta.c" "$src/bitboard.c" \
    "$src/sf_features.c" -Wl,--gc-sections -o "$tmp/delta"
"$tmp/delta"
