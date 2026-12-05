#!/usr/bin/env bash
# The Linux release: tools/build-linux.sh [--no-tar] [--no-appimage]
#
# Builds black in a container (tools/linux/Containerfile, Ubuntu 24.04 through podman), so the release runs on any
# distribution with glibc 2.39 or newer, and packages both BlackVR-x86_64.AppImage and BLACK-VR-Linux.tar.xz:
# the executable, the OpenXR loader, the compiler folder the first start recompiles the player's game code with
# (xbe_recomp, a stripped X86-only multicall llvm providing clang + ld.lld, and headers), the launch scripts and
# the licences. The first run builds the container image and multicall llvm once (cached outside $OUT).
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

tar=1
appimage=1
for arg in "$@"; do
    case $arg in
        --no-tar) tar=0 ;;
        --no-appimage) appimage=0 ;;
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
     mkdir -p $STAGE/assets $STAGE/lib $STAGE/tools $STAGE/licenses
     cp $OUT/black $STAGE/
     cp -L /usr/local/lib/libopenxr_loader.so.1 $STAGE/lib/
     # the compiler folder without its work folder: no game code goes in the archive, the first start builds it
     tar -C $OUT -cf - --exclude=work compiler | tar -xf - -C $STAGE
     strip --strip-unneeded -o $STAGE/compiler/llvm $LLVM_BUILD/bin/llvm
     chmod +x $STAGE/compiler/llvm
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
     for f in $STAGE/black $STAGE/compiler/xbe_recomp $STAGE/compiler/llvm; do
         extra=\$(LD_LIBRARY_PATH=$STAGE/lib ldd \$f | awk '{print \$1}' | grep -vE '^(linux-vdso|/lib64/ld-linux|lib(c|m|dl|pthread|rt|stdc\+\+|gcc_s|vulkan|openxr_loader)\.so)' || true)
         [ -z \"\$extra\" ] || { echo \"\$f needs \$extra\"; exit 1; }
     done"

if [ $tar = 1 ]; then
    ARCHIVE=$ROOT/BLACK-VR-Linux.tar.xz
    rm -f "$ARCHIVE"
    tar -C "$OUT/release" -cJf "$ARCHIVE" BLACK-VR
    echo "      $ARCHIVE ($(du -h "$ARCHIVE" | cut -f1))"
fi

if [ $appimage = 1 ]; then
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
    cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
HERE="$(dirname "$(readlink -f "$0")")"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export BLACK_VR="${BLACK_VR:-1}"

install_launcher() {
    local target="${APPIMAGE:-$HERE/usr/bin/black}"
    local data_home="${XDG_DATA_HOME:-$HOME/.local/share}"
    local apps_dir="$data_home/applications"
    local icons_dir="$data_home/icons/hicolor/512x512/apps"
    mkdir -p "$apps_dir" "$icons_dir"
    if [[ -f "$HERE/black-vr.png" ]]; then
        cp -f "$HERE/black-vr.png" "$icons_dir/black-vr.png"
    fi
    local escaped="${target//\\/\\\\}"
    escaped="${escaped//\"/\\\"}"
    escaped="${escaped//\$/\\\$}"
    escaped="${escaped//\`/\\\`}"
    cat > "$apps_dir/black-vr.desktop" <<DESKTOP
[Desktop Entry]
# Managed by Black VR
Type=Application
Name=Black VR
Comment=Black (2006 Xbox) in VR
Exec="$escaped"
Icon=black-vr
StartupWMClass=black-vr
Categories=Game;ActionGame;X-WiVRn-VR;
Terminal=false
DESKTOP
    if command -v update-desktop-database >/dev/null 2>&1; then
        update-desktop-database "$apps_dir" >/dev/null 2>&1 || true
    fi
    if command -v gtk-update-icon-cache >/dev/null 2>&1; then
        gtk-update-icon-cache -q -t -f "$data_home/icons/hicolor" >/dev/null 2>&1 || true
    fi
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --install-launcher)
            install_launcher
            echo "Installed ${XDG_DATA_HOME:-$HOME/.local/share}/applications/black-vr.desktop"
            exit 0 ;;
        --no-vr) export BLACK_VR=0 ;;
        --screen) export BLACK_VR_IMMERSIVE=0 ;;
        --button-reload) export BLACK_VR_MANUAL_RELOAD=0 ;;
        --smooth-turn) export BLACK_VR_TURN=smooth ;;
        --manual-pump) export BLACK_VR_MANUAL_PUMP=1 ;;
        --auto-pump) export BLACK_VR_MANUAL_PUMP=0 ;;
        --plane-hud) export BLACK_VR_HUD=plane ;;
        --perf) export XBE_PERF=1 ;;
        --help)
            echo 'Usage: BlackVR-x86_64.AppImage [--install-launcher] [--no-vr] [--screen] [--button-reload] [--manual-pump|--auto-pump] [--smooth-turn] [--plane-hud] [--perf]'
            exit 0 ;;
        *) break ;;
    esac
    shift
done

# Refresh Exec= if the user previously installed our managed desktop entry and later moved the AppImage.
if [[ -n "${APPIMAGE:-}" ]]; then
    MANAGED_DESKTOP="${XDG_DATA_HOME:-$HOME/.local/share}/applications/black-vr.desktop"
    if [[ -f "$MANAGED_DESKTOP" ]] && grep -q '^# Managed by Black VR$' "$MANAGED_DESKTOP"; then
        if ! grep -Fqx "Exec=\"$APPIMAGE\"" "$MANAGED_DESKTOP"; then
            install_launcher
        fi
    fi
fi

# WiVRn's user service starts apps without WAYLAND_DISPLAY or DISPLAY; find the live desktop session so SDL opens.
if [[ -z "${WAYLAND_DISPLAY:-}" && -z "${DISPLAY:-}" ]]; then
    for sock in "$XDG_RUNTIME_DIR"/wayland-[0-9]*; do
        if [[ -S "$sock" ]]; then
            export WAYLAND_DISPLAY="$(basename "$sock")"
            break
        fi
    done
    if [[ -z "${WAYLAND_DISPLAY:-}" ]]; then
        export DISPLAY=:0
    fi
fi

DATA_DIR="${BLACK_DATA_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/black-vr}"
mkdir -p "$DATA_DIR"
if command -v flock >/dev/null 2>&1; then
    exec 9>"$DATA_DIR/.lock"
    if ! flock -w 3 9; then
        echo 'Black VR is still running.' >&2
        exit 1
    fi
fi
if [[ "${BLACK_VR_GAMEMODE:-1}" != 0 ]] && command -v gamemoderun >/dev/null 2>&1; then
    exec gamemoderun "$HERE/usr/bin/black" "$@"
fi
exec "$HERE/usr/bin/black" "$@"
EOF
    chmod +x "$APPDIR/AppRun"
    APPIMAGE_OUT=$ROOT/BlackVR-x86_64.AppImage
    rm -f "$APPIMAGE_OUT"
    run "ARCH=x86_64 APPIMAGE_EXTRACT_AND_RUN=1 $APPIMAGETOOL --no-appstream $APPDIR BlackVR-x86_64.AppImage >/dev/null"
    chmod +x "$APPIMAGE_OUT"
    echo "      $APPIMAGE_OUT ($(du -h "$APPIMAGE_OUT" | cut -f1))"
fi
