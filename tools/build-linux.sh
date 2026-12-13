#!/usr/bin/env bash
# The Linux release: tools/build-linux.sh
#
# Builds black in a container (tools/linux/Containerfile, Ubuntu 24.04 through podman), so the release runs on any
# distribution with glibc 2.39 or newer, and packages it as BlackVR-x86_64.AppImage: the executable, the OpenXR
# loader, the compiler folder the first start recompiles the player's game code with (xbe_recomp, a stripped
# X86-only multicall llvm providing clang + ld.lld, and headers), the launch script and the licences. The first run
# builds the container image and multicall llvm once (cached outside $OUT).
# assets/default.xbe must be present, as for build.sh: the build recompiles it to check the hooks against it, and no
# game code goes into the release.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
IMAGE=black-vr-linux-build:1
OUT=out/build/linux
LLVM_TAG=llvmorg-20.1.8
LLVM_SRC=out/build/linux-llvm-src
LLVM_BUILD=out/build/linux-llvm-build
APPIMAGETOOL=out/build/linux-tools/appimagetool-x86_64.AppImage

[ $# = 0 ] || { echo "usage: tools/build-linux.sh"; exit 1; }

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
run() { podman run --rm --security-opt label=disable --userns=keep-id ${BLACK_VERSION:+-e "BLACK_VERSION=$BLACK_VERSION"} -v "$ROOT:/src" -w /src "$IMAGE" bash -euc "$1"; }

step 1/4 "Build environment ($IMAGE)"
podman image exists "$IMAGE" || podman build -t "$IMAGE" -f tools/linux/Containerfile tools/linux

step 2/4 "X86 clang + ld.lld ($LLVM_TAG) for first-launch recompilation"
if [ ! -f "$LLVM_BUILD/bin/llvm" ]; then
    if [ ! -d "$LLVM_SRC/llvm" ]; then
        rm -rf "$LLVM_SRC"
        git clone -q --depth 1 --filter=blob:none --sparse --branch "$LLVM_TAG" \
            https://github.com/llvm/llvm-project.git "$LLVM_SRC"
        git -C "$LLVM_SRC" sparse-checkout set cmake llvm clang lld third-party libunwind
    fi
    run "cmake -S $LLVM_SRC/llvm -B $LLVM_BUILD -G Ninja \
             -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DLLVM_USE_LINKER=lld \
             -DCMAKE_C_FLAGS='-march=x86-64-v2 -g0' -DCMAKE_CXX_FLAGS='-march=x86-64-v2 -g0' \
             -DLLVM_TARGETS_TO_BUILD=X86 \
             -DLLVM_ENABLE_PROJECTS='clang;lld' \
             -DLLVM_TOOL_LLVM_DRIVER_BUILD=ON \
             -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF \
             -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF -DLLVM_ENABLE_CURL=OFF \
             -DLLVM_ENABLE_HTTPLIB=OFF -DLLVM_ENABLE_FFI=OFF \
             -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
             -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_OCAMLDOC=OFF \
             -DCLANG_ENABLE_ARCMT=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF \
             -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DCLANG_PLUGIN_SUPPORT=OFF >/dev/null
         ninja -C $LLVM_BUILD llvm"
fi

step 3/4 "black"
run "cmake -S . -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
         -DCMAKE_C_FLAGS=-march=x86-64-v2 -DCMAKE_CXX_FLAGS=-march=x86-64-v2 >/dev/null
     cmake --build $OUT --target Black compiler_files"

step 4/4 "Package"
STAGE=$OUT/release/BLACK-VR
run "rm -rf $OUT/release
     mkdir -p $STAGE/assets $STAGE/lib $STAGE/licenses
     cp $OUT/black $STAGE/
     cp -L /usr/local/lib/libopenxr_loader.so.1 $STAGE/lib/
     # the compiler folder without its work folder: no game code goes in the AppImage, the first start builds it
     tar -C $OUT -cf - --exclude=work compiler | tar -xf - -C $STAGE
     strip --strip-unneeded -o $STAGE/compiler/llvm $LLVM_BUILD/bin/llvm
     chmod +x $STAGE/compiler/llvm
     python3 tools/abi_stamp.py $STAGE/compiler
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
     for f in $STAGE/black $STAGE/compiler/xbe_recomp $STAGE/compiler/llvm; do
         extra=\$(LD_LIBRARY_PATH=$STAGE/lib ldd \$f | awk '{print \$1}' | grep -vE '^(linux-vdso|/lib64/ld-linux|lib(c|m|dl|pthread|rt|stdc\+\+|gcc_s|vulkan|openxr_loader)\.so)' || true)
         [ -z \"\$extra\" ] || { echo \"\$f needs \$extra\"; exit 1; }
     done"

mkdir -p "$(dirname "$APPIMAGETOOL")"
if [ ! -x "$APPIMAGETOOL" ]; then
    curl -sSfL -o "$APPIMAGETOOL" \
        "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage"
    chmod +x "$APPIMAGETOOL"
fi
APPDIR=$OUT/release/BlackVR.AppDir
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" "$APPDIR/usr/share/doc/black-vr"
cp "$STAGE/black" "$APPDIR/usr/bin/"
cp -a "$STAGE/lib" "$STAGE/compiler" "$APPDIR/usr/bin/"
cp -a "$STAGE/licenses" "$STAGE/README.md" "$STAGE/LICENSE" "$APPDIR/usr/share/doc/black-vr/"
cp android/res/mipmap-xxxhdpi/ic_launcher.png "$APPDIR/black-vr.png"
ln -sf black-vr.png "$APPDIR/.DirIcon"
cat > "$APPDIR/black-vr.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Black VR
Comment=Black (2006 Xbox) in VR
Exec=black-vr
Icon=black-vr
StartupWMClass=black-vr
Categories=Game;ActionGame;X-WiVRn-VR;
Terminal=false
EOF
# the launcher a build from source uses too
cp tools/launch-vr.sh "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"
APPIMAGE_OUT=$ROOT/BlackVR-x86_64.AppImage
rm -f "$APPIMAGE_OUT"
run "ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 $APPIMAGETOOL --no-appstream $APPDIR BlackVR-x86_64.AppImage >/dev/null"
chmod +x "$APPIMAGE_OUT"
echo "      $APPIMAGE_OUT ($(du -h "$APPIMAGE_OUT" | cut -f1))"
