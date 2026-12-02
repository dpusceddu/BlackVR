#!/usr/bin/env bash
# The Linux release: tools/build-linux.sh [--no-tar]
#
# Builds black in a container (tools/linux/Containerfile, Ubuntu 24.04 through podman), so the release runs on any
# distribution with glibc 2.39 or newer, and packages BLACK-VR-Linux.tar.xz: the executable, the OpenXR loader it
# brings, the compiler folder the first start builds the player's game code with (xbe_recomp and its headers; clang and
# ld.lld are the player's own), the launch scripts and the licences. It unpacks into a folder of its own, BLACK-VR.
# The first run builds the container image once.
# assets/default.xbe must be present, as for build.sh: the build recompiles it to check the hooks against it, and no
# game code goes into the archive.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
IMAGE=black-vr-linux-build:1
OUT=out/build/linux

tar=1
for arg in "$@"; do
    case $arg in
        --no-tar) tar=0 ;;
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
command -v podman >/dev/null || fail "Install podman."
# the tree is mounted as it is: no SELinux relabelling, and files are written as the user running this
run() { podman run --rm --security-opt label=disable --userns=keep-id -v "$ROOT:/src" -w /src "$IMAGE" bash -euc "$1"; }

step 1/3 "Build environment ($IMAGE)"
podman image exists "$IMAGE" || podman build -t "$IMAGE" -f tools/linux/Containerfile tools/linux

step 2/3 "black"
run "cmake -S . -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
         -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2 >/dev/null
     cmake --build $OUT --target Black compiler_files"

step 3/3 "Package"
STAGE=$OUT/release/BLACK-VR
run "rm -rf $OUT/release
     mkdir -p $STAGE/assets $STAGE/lib $STAGE/tools $STAGE/licenses
     cp $OUT/black $STAGE/
     cp -L /usr/local/lib/libopenxr_loader.so.1 $STAGE/lib/
     # the compiler folder without its work folder: no game code goes in the archive, the first start builds it
     tar -C $OUT -cf - --exclude=work compiler | tar -xf - -C $STAGE
     python3 tools/abi_stamp.py $STAGE/compiler
     cp run-vr.sh $STAGE/
     cp tools/launch-vr.sh tools/install-vr-launcher.sh $STAGE/tools/
     cp README.md LICENSE $STAGE/
     # the notices of what black and the OpenXR loader are built from
     L=$STAGE/licenses
     cp sdk/LICENSE \$L/XboxXBE-Recomp.txt
     cp sdk/THIRD_PARTY.txt \$L/XboxXBE-Recomp-third-party.txt
     deps=$OUT/_deps
     cp \$deps/imgui-src/LICENSE.txt \$L/imgui.txt
     cp \$deps/sdl3-src/LICENSE.txt \$L/SDL3.txt
     cp \$deps/tomlplusplus-src/LICENSE \$L/tomlplusplus.txt
     cp \$deps/vma-src/LICENSE.txt \$L/VulkanMemoryAllocator.txt
     cp \$deps/zydis-src/LICENSE \$L/zydis.txt
     cp /usr/local/share/licenses/*.txt \$L/
     # nothing beyond what every distribution has: glibc, libstdc++, libgcc and the Vulkan loader
     for f in $STAGE/black $STAGE/compiler/xbe_recomp; do
         extra=\$(LD_LIBRARY_PATH=$STAGE/lib ldd \$f | awk '{print \$1}' | grep -vE '^(linux-vdso|/lib64/ld-linux|lib(c|m|dl|pthread|rt|stdc\+\+|gcc_s|vulkan|openxr_loader)\.so)' || true)
         [ -z \"\$extra\" ] || { echo \"\$f needs \$extra\"; exit 1; }
     done"
[ $tar = 1 ] || exit 0
ARCHIVE=$ROOT/BLACK-VR-Linux.tar.xz
rm -f "$ARCHIVE"
tar -C "$OUT/release" -cJf "$ARCHIVE" BLACK-VR
echo "      $ARCHIVE"
