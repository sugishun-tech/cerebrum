#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Compile the C and C++ sides in a temporary directory. The reference source
# tree must be an unmodified checkout of official-stockfish/Stockfish sf_19.
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
src="$here/../../src"
ref=$(CDPATH='' cd -- "${1:?usage: build.sh path/to/Stockfish-sf_19}/src" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
flags="-ffunction-sections -fdata-sections -DIS_64BIT -O2"
"${CC:-gcc}" $flags -std=gnu17 -I"$src" -c "$here/check.c" "$src/bitboard.c" "$src/sf_features.c"
"${CXX:-g++}" $flags -std=c++20 -I"$ref" "$here/ref.cc" "$ref/attacks.cpp" \
    "$ref"/nnue/features/*.cpp ./*.o -Wl,--gc-sections -o compare
./compare
