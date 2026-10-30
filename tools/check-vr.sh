#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
binary=$(mktemp "${TMPDIR:-/tmp}/black-vr-check.XXXXXX")
trap 'rm -f "$binary"' EXIT
"${CXX:-c++}" -std=c++20 -O2 -pthread -Isrc -Isdk/runtime tools/vr-check.cpp src/vr/weapons.cpp src/vr/tracking.cpp src/vr/game_input.cpp -o "$binary"
"$binary"
"$binary" --auto-pump
"$binary" --button-reload
