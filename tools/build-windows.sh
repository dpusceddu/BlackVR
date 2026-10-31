#!/usr/bin/env bash
# The Windows release, built on Linux: tools/build-windows.sh [--accept-microsoft-license] [--no-zip]
#
# Cross-compiles BLACK.exe with the host's clang for x86_64-pc-windows-msvc and packages BLACK-VR-Windows.zip:
# the executable, the OpenXR loader and the compiler folder the first start builds the player's game code with.
# Everything it fetches goes under BLACK_WIN_DEPS (.local/windows by default), once:
#   - the MSVC C runtime and Windows SDK, through xwin: Microsoft's license applies, so the first run needs
#     --accept-microsoft-license (https://go.microsoft.com/fwlink/?LinkId=2086102)
#   - LLVM's Windows clang.exe and lld-link.exe, which the release carries for the first start
#   - Vulkan's import library (from the Khronos loader's export list) and headers (the host's vulkan-headers)
#   - shaderc, built from source as one static library
# Wine runs the Windows recompiler and lld-link.exe while building, as the binfmt handler for .exe files.
# assets/default.xbe must be present, as for build.sh: the build recompiles it to check the hooks against it, and no
# game code goes into the zip.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
D=${BLACK_WIN_DEPS:-$ROOT/.local/windows}
export BLACK_WIN_DEPS=$D
OUT=out/build/windows

XWIN_VERSION=0.10.0
XWIN_SHA256=d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
LLVM_VERSION=22.1.8
VULKAN_LOADER_TAG=v1.4.341
SHADERC_TAG=v2026.1

accept=0
zip=1
for arg in "$@"; do
    case $arg in
        --accept-microsoft-license) accept=1 ;;
        --no-zip) zip=0 ;;
        *) echo "unknown option $arg"; exit 1 ;;
    esac
done

fail() {
    echo
    echo "  BUILD FAILED. $1"
    echo
    exit 1
}
step() { echo "[$1] $2"; }

[ -f assets/default.xbe ] || fail "Put the game files in assets first, as for build.sh."
missing=
for tool in clang clang++ lld-link llvm-rc llvm-ar llvm-mt cmake ninja git curl 7z python3 wine; do
    command -v $tool >/dev/null || missing="$missing $tool"
done
[ -f /usr/include/vulkan/vulkan.h ] || missing="$missing vulkan-headers"
if [ -n "$missing" ]; then
    echo "      missing:$missing"
    echo "      Fedora: sudo dnf install clang lld llvm cmake ninja-build git curl p7zip python3 wine vulkan-headers"
    fail "Install the missing tools, then run this again."
fi
[ -e /proc/sys/fs/binfmt_misc/windows ] || fail "Wine is not registered for .exe files (systemctl restart systemd-binfmt)."
mkdir -p "$D/dl"
# a Wine prefix of the build's own, without Wine's Mono and Gecko prompts
export WINEPREFIX=${WINEPREFIX:-$D/wine} WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES=${WINEDLLOVERRIDES:-mscoree,mshtml=}

step 1/6 "MSVC runtime and Windows SDK (xwin)"
if [ ! -d "$D/xwin/crt/include" ]; then
    [ $accept = 1 ] || fail "The first run downloads Microsoft's C runtime and SDK: rerun with --accept-microsoft-license."
    tarball=xwin-$XWIN_VERSION-x86_64-unknown-linux-musl.tar.gz
    curl -sSfL -o "$D/dl/$tarball" "https://github.com/Jake-Shadle/xwin/releases/download/$XWIN_VERSION/$tarball"
    echo "$XWIN_SHA256  $D/dl/$tarball" | sha256sum -c --quiet || fail "xwin's download does not match its checksum."
    tar -xzf "$D/dl/$tarball" -C "$D/dl"
    "$D/dl/xwin-$XWIN_VERSION-x86_64-unknown-linux-musl/xwin" --accept-license --cache-dir "$D/xwin-cache" \
        splat --output "$D/xwin"
fi

step 2/6 "Toolchain: host clang, LLVM $LLVM_VERSION for Windows"
mkdir -p "$D/toolchain/bin"
ln -sf "$(command -v clang)" "$D/toolchain/bin/clang"
ln -sf "$(command -v clang++)" "$D/toolchain/bin/clang++"
if [ ! -f "$D/toolchain/bin/clang.exe" ] || [ ! -f "$D/toolchain/bin/lld-link.exe" ]; then
    installer=LLVM-$LLVM_VERSION-win64.exe
    [ -f "$D/dl/$installer" ] || curl -sSfL -o "$D/dl/$installer" \
        "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VERSION/$installer"
    7z e -y -o"$D/toolchain/bin" "$D/dl/$installer" bin/clang.exe bin/lld-link.exe >/dev/null
fi
chmod +x "$D/toolchain/bin/clang.exe" "$D/toolchain/bin/lld-link.exe"  # run through Wine by the build

step 3/6 "Vulkan headers and import library"
mkdir -p "$D/vulkan/Include" "$D/vulkan/Lib"
cp -r /usr/include/vulkan /usr/include/vk_video "$D/vulkan/Include/"
if [ ! -f "$D/vulkan/Lib/vulkan-1.lib" ]; then
    curl -sSfL -o "$D/dl/vulkan-1.def" \
        "https://raw.githubusercontent.com/KhronosGroup/Vulkan-Loader/$VULKAN_LOADER_TAG/loader/vulkan-1.def"
    lld-link /lib /machine:x64 /def:"$D/dl/vulkan-1.def" /out:"$D/vulkan/Lib/vulkan-1.lib"
fi

step 4/6 "shaderc $SHADERC_TAG"
if [ ! -f "$D/vulkan/Lib/shaderc_combined.lib" ]; then
    if [ ! -d "$D/shaderc-src/third_party/glslang" ]; then
        rm -rf "$D/shaderc-src"
        git clone -q --depth 1 --branch $SHADERC_TAG https://github.com/google/shaderc.git "$D/shaderc-src"
        (cd "$D/shaderc-src" && python3 utils/git-sync-deps)
    fi
    cmake -S "$D/shaderc-src" -B "$D/shaderc-build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/windows/toolchain.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DSHADERC_SKIP_TESTS=ON \
        -DSHADERC_SKIP_EXAMPLES=ON -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSHADERC_ENABLE_WERROR_COMPILE=OFF -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_SKIP_TESTS=ON \
        -DENABLE_GLSLANG_BINARIES=OFF >/dev/null
    cmake --build "$D/shaderc-build" --target shaderc_combined
    cp "$D/shaderc-build/libshaderc/shaderc_combined.lib" "$D/vulkan/Lib/"
fi
cp -r "$D/shaderc-src/libshaderc/include/shaderc" "$D/vulkan/Include/"

step 5/6 "BLACK.exe"
cmake -S . -B $OUT -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/windows/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DVulkan_INCLUDE_DIR="$D/vulkan/Include" -DVulkan_LIBRARY="$D/vulkan/Lib/vulkan-1.lib" >/dev/null
cmake --build $OUT --target Black compiler_files

step 6/6 "Package"
[ $zip = 1 ] || exit 0
ZIP=$ROOT/BLACK-VR-Windows.zip
STAGE=$OUT/release
rm -rf "$STAGE" "$ZIP"
mkdir -p "$STAGE/assets"
cp $OUT/BLACK.exe $OUT/openxr_loader.dll "$STAGE/"
# the compiler folder without its work folder: no game code goes in the zip, the first start builds it
(cd $OUT && tar -cf - --exclude=work compiler) | tar -xf - -C "$STAGE"
# the Visual C++ runtime, when $D/vcredist holds it (msvcp140.dll, vcruntime140.dll, vcruntime140_1.dll from a
# Windows PC or Microsoft's redistributable); without it the player installs the Visual C++ Redistributable
if [ -d "$D/vcredist" ]; then
    cp "$D"/vcredist/*.dll "$STAGE/"
    cp "$D"/vcredist/msvcp140.dll "$D"/vcredist/vcruntime140.dll "$STAGE/compiler/"
fi
# the notices of what BLACK.exe and openxr_loader.dll link in
L=$STAGE/licenses
mkdir -p "$L"
cp sdk/LICENSE "$L/XboxXBE-Recomp.txt"
cp sdk/THIRD_PARTY.txt "$L/XboxXBE-Recomp-third-party.txt"
deps=$OUT/_deps
cp $deps/imgui-src/LICENSE.txt "$L/imgui.txt"
cp $deps/openxr-src/LICENSE "$L/openxr-loader.txt"
cp $deps/sdl3-src/LICENSE.txt "$L/SDL3.txt"
cp $deps/tomlplusplus-src/LICENSE "$L/tomlplusplus.txt"
cp $deps/vma-src/LICENSE.txt "$L/VulkanMemoryAllocator.txt"
cp $deps/zydis-src/LICENSE "$L/zydis.txt"
cp "$D/shaderc-src/LICENSE" "$L/shaderc.txt"
cp "$D/shaderc-src/third_party/glslang/LICENSE.txt" "$L/glslang.txt"
cp "$D/shaderc-src/third_party/spirv-tools/LICENSE" "$L/SPIRV-Tools.txt"
cp "$D/shaderc-src/third_party/spirv-headers/LICENSE" "$L/SPIRV-Headers.txt"
(cd "$STAGE" && 7z a -tzip "$ZIP" . >/dev/null)
echo "      $ZIP"
