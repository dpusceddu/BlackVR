#!/usr/bin/env bash
# Linux build: build.sh [debug]  (debug: the release build's optimisation with full logs)
set -e
GAME_TITLE="Black - XBE Recomp"
GAME_XBE=default.xbe
GAME_EXE=black
cd "$(dirname "$0")"
PRESET=release
[ "$1" = debug ] && PRESET=debug
OUT=out/build/$PRESET

echo
echo "  $GAME_TITLE"
echo "  =================="
echo

fail() {
    echo
    echo "  BUILD FAILED. $1"
    echo
    exit 1
}

if [ ! -f "assets/$GAME_XBE" ]; then
    echo "  Put the full game files in the assets folder first:"
    echo "    $PWD/assets"
    echo "  Prepare an ISO with tools/prepare_assets.py, or supply the extracted game with its XBE."
    fail
fi

# ---------------------------------------------------------------- toolchain
echo "[1/3] Toolchain"
missing=
for tool in clang++ cmake ninja git pkg-config; do
    command -v $tool >/dev/null || missing="$missing $tool"
done
for lib in vulkan shaderc openxr; do
    pkg-config --exists $lib 2>/dev/null || missing="$missing $lib"
done
if [ -n "$missing" ]; then
    echo "      missing:$missing"
    echo "      Arch:          sudo pacman -S clang lld cmake ninja git pkgconf vulkan-headers vulkan-icd-loader shaderc openxr"
    echo "      Debian/Ubuntu: sudo apt install clang lld cmake ninja-build git pkg-config libvulkan-dev libshaderc-dev libopenxr-dev"
    echo "                     and SDL3's build dependencies (libx11-dev libxext-dev libwayland-dev libxkbcommon-dev"
    echo "                     libpipewire-0.3-dev libpulse-dev libasound2-dev libudev-dev libdecor-0-dev)"
    echo "      Fedora:        sudo dnf install clang lld cmake ninja-build git pkgconf vulkan-loader-devel libshaderc-devel openxr-devel"
    fail "Install the missing tools, then run this again."
fi
echo "      $(clang++ --version | head -1)"

# ---------------------------------------------------------------- symbols
echo "[2/3] XDK symbols"
cmake --preset $PRESET >/dev/null || fail "Read the last message above."
if grep -q '^\[symbols\]' config/game.toml 2>/dev/null; then
    echo "      config/game.toml already written"
else
    cmake --build "$OUT" --target xbe_symbols >/dev/null || fail "Read the last message above."
    SDK=$(head -1 "$OUT/sdk_dir.txt")
    mkdir -p config
    "$OUT/xbe_symbols" "assets/$GAME_XBE" "$SDK/xdk" --library Black.dll --out config/game.toml ||
        fail "Read the last message above."
fi

# ---------------------------------------------------------------- game
echo "[3/3] Game code"
echo "      the first build recompiles $GAME_XBE: 15 to 60 minutes on weaker systems ..."
cmake --build "$OUT" -j "${BLACK_BUILD_JOBS:-2}" || fail "Read the last message above."

echo
echo "  $GAME_TITLE built."
echo "  $OUT/$GAME_EXE"
echo
