#!/usr/bin/env bash
# Meta Quest build from source:
#   tools/build-quest.sh [install]          Dev APK carrying libblack_code.so (fast iteration; not redistributable)
#   tools/build-quest.sh release [install]  Distributable APK (no libblack_code.so; recompiles from ISO on Quest)
#   tools/build-quest.sh push-code          Build libblack_code.so on this computer and push it to the connected Quest
#
# Optional signing & version env vars for public releases:
#   BLACK_KEYSTORE=/path/to/release.keystore  BLACK_KEY_ALIAS=blackvr
#   BLACK_STORE_PASS=...                      BLACK_KEY_PASS=... (defaults to BLACK_STORE_PASS)
#   BLACK_VERSION_CODE=2                      BLACK_VERSION_NAME=0.2
#
# Needs the Android SDK (a platform and build-tools) with an NDK, a JDK, cmake and ninja.
set -euo pipefail
cd "$(dirname "$0")/.."

MODE=dev
INSTALL=0
for arg in "$@"; do
    case "$arg" in
        release) MODE=release ;;
        push-code) MODE=push-code ;;
        install) INSTALL=1 ;;
        *) echo "Usage: tools/build-quest.sh [release|push-code] [install]" >&2; exit 1 ;;
    esac
done

SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}
NDK=${ANDROID_NDK_HOME:-$(ls -d "$SDK"/ndk/* 2>/dev/null | sort -V | tail -1)}
BUILD_TOOLS=$(ls -d "$SDK"/build-tools/* 2>/dev/null | sort -V | tail -1)
ANDROID_JAR=$(ls -d "$SDK"/platforms/android-* 2>/dev/null | sort -V | tail -1)/android.jar
API=34  # Horizon OS's Android 14: Vulkan 1.3's functions are in its libvulkan.so
HOST=out/build/host-tools
OUT=out/build/quest
SHADERC_TAG=v2026.1  # as tools/build-windows.sh: the NDK's own shaderc (2022) knows no SV_ViewID
SHADERC_SRC=out/build/quest-shaderc-src
SHADERC=out/build/quest-shaderc-build
LLVM_TAG=llvmorg-20.1.8
LLVM_SRC=out/build/quest-llvm-src
LLVM_BUILD=out/build/quest-llvm-build
APK=$OUT/black-vr.apk
[ "$MODE" = release ] && APK=$OUT/black-vr-release.apk

fail() {
    echo "BUILD FAILED. $1" >&2
    exit 1
}
[ -f assets/default.xbe ] || fail "Put the game's default.xbe in assets (tools/prepare_assets.py extracts it from an ISO)."
[ -d "$NDK" ] || fail "No Android NDK under $SDK/ndk; set ANDROID_NDK_HOME."
[ -f "$ANDROID_JAR" ] && [ -d "$BUILD_TOOLS" ] || fail "No Android platform or build-tools under $SDK."
for tool in cmake ninja git python3 javac keytool; do
    command -v $tool >/dev/null || fail "$tool is missing."
done
LLVM=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
SYSLIB=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/sysroot/usr/lib/aarch64-linux-android/$API | head -1)

echo "[1/5] Recompiler for this computer"
[ -f $HOST/build.ninja ] || cmake -S . -B $HOST -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBE_TOOLS_ONLY=ON >/dev/null
ninja -C $HOST xbe_recomp >/dev/null

echo "[2/5] shaderc $SHADERC_TAG for the headset"
if [ ! -f $SHADERC/libshaderc/libshaderc_combined.a ]; then
    if [ ! -d $SHADERC_SRC/third_party/glslang ]; then
        rm -rf $SHADERC_SRC
        git clone -q --depth 1 --branch $SHADERC_TAG https://github.com/google/shaderc.git $SHADERC_SRC
        (cd $SHADERC_SRC && python3 utils/git-sync-deps >/dev/null 2>&1)
    fi
    cmake -S $SHADERC_SRC -B $SHADERC -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static -DSHADERC_SKIP_TESTS=ON -DSHADERC_SKIP_EXAMPLES=ON \
        -DSHADERC_SKIP_COPYRIGHT_CHECK=ON -DSHADERC_ENABLE_WERROR_COMPILE=OFF -DSPIRV_SKIP_EXECUTABLES=ON \
        -DSPIRV_SKIP_TESTS=ON -DENABLE_GLSLANG_BINARIES=OFF >/dev/null
    ninja -C $SHADERC shaderc_combined >/dev/null
fi

if [ "$MODE" = release ]; then
    echo "[2b/5] AArch64 clang + ld.lld ($LLVM_TAG) for on-headset compilation"
    if [ ! -f $LLVM_BUILD/bin/llvm ]; then
        if [ ! -d $LLVM_SRC/llvm ]; then
            rm -rf $LLVM_SRC
            git clone -q --depth 1 --filter=blob:none --sparse --branch $LLVM_TAG \
                https://github.com/llvm/llvm-project.git $LLVM_SRC
            git -C $LLVM_SRC sparse-checkout set cmake llvm clang lld third-party libunwind
        fi
        cmake -S $LLVM_SRC/llvm -B $LLVM_BUILD -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
            -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_C_FLAGS="-march=armv8.2-a -g0 -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections" \
            -DCMAKE_CXX_FLAGS="-march=armv8.2-a -g0 -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections" \
            -DCMAKE_EXE_LINKER_FLAGS="-Wl,--gc-sections" \
            -DLLVM_TARGETS_TO_BUILD=AArch64 \
            -DLLVM_ENABLE_PROJECTS="clang;lld" \
            -DLLVM_TOOL_LLVM_DRIVER_BUILD=ON \
            -DLLVM_ENABLE_ZLIB=FORCE_ON -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF \
            -DLLVM_ENABLE_CURL=OFF -DLLVM_ENABLE_HTTPLIB=OFF -DLLVM_ENABLE_FFI=OFF \
            -DLLVM_ENABLE_TERMINFO=OFF -DLLVM_ENABLE_Z3_SOLVER=OFF \
            -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
            -DLLVM_INCLUDE_DOCS=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_OCAMLDOC=OFF \
            -DCLANG_ENABLE_ARCMT=OFF -DCLANG_ENABLE_STATIC_ANALYZER=OFF \
            -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DCLANG_PLUGIN_SUPPORT=OFF >/dev/null
        ninja -C $LLVM_BUILD llvm
    fi
fi

echo "[3/5] Game and runtime for the headset"
if [ ! -f $OUT/build.ninja ]; then
    cmake -S . -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
        -DCMAKE_C_FLAGS=-march=armv8.2-a -DCMAKE_CXX_FLAGS=-march=armv8.2-a \
        -DXBE_HOST_RECOMP="$PWD/$HOST/compiler/xbe_recomp" \
        -DXBE_SHADERC="$PWD/$SHADERC/libshaderc/libshaderc_combined.a" \
        -DXBE_SHADERC_INCLUDE="$PWD/$SHADERC_SRC/libshaderc/include" >/dev/null
fi

if [ "$MODE" = push-code ]; then
    ninja -C $OUT Black Black_so
    STRIPPED=$OUT/libblack_code.stripped.so
    "$LLVM/llvm-strip" --strip-unneeded -o "$STRIPPED" "$OUT/libblack_code.so"
    echo "[4/5] Pushing prebuilt libblack_code.so ($(du -h "$STRIPPED" | cut -f1)) to headset"
    adb push "$STRIPPED" /storage/emulated/0/Android/data/org.blackvr.game/files/libblack_code.so
    echo "[5/5] Done"
    exit 0
fi

if [ "$MODE" = release ]; then
    ninja -C $OUT Black xbe_recomp compiler_files
else
    ninja -C $OUT Black Black_so
fi

echo "[4/5] APK ($MODE)"
STAGE=$OUT/apk
rm -rf $STAGE && mkdir -p $STAGE/classes $STAGE/dex $STAGE/files/lib/arm64-v8a
javac -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$ANDROID_JAR" -d $STAGE/classes \
    $(find $OUT/_deps/sdl3-src/android-project/app/src/main/java android/src -name '*.java')
"$BUILD_TOOLS/d8" --release --min-api $API --lib "$ANDROID_JAR" --output $STAGE/dex $(find $STAGE/classes -name '*.class')
AAPT_VER=()
[ -n "${BLACK_VERSION_CODE:-}" ] && AAPT_VER+=(--version-code "$BLACK_VERSION_CODE")
[ -n "${BLACK_VERSION_NAME:-}" ] && AAPT_VER+=(--version-name "$BLACK_VERSION_NAME")
# without it aapt2 keeps the manifest's own version and only fills in a missing one
[ ${#AAPT_VER[@]} -gt 0 ] && AAPT_VER+=(--replace-version)
AAPT_RES=()
if [ -d android/res ]; then
    "$BUILD_TOOLS/aapt2" compile --dir android/res -o $STAGE/res.zip
    AAPT_RES=($STAGE/res.zip)
fi
"$BUILD_TOOLS/aapt2" link --manifest android/AndroidManifest.xml -I "$ANDROID_JAR" --min-sdk-version $API \
    --target-sdk-version $API "${AAPT_VER[@]}" "${AAPT_RES[@]}" -o $STAGE/unsigned.apk
cp $STAGE/dex/classes.dex $STAGE/files/

"$LLVM/llvm-strip" --strip-unneeded -o $STAGE/files/lib/arm64-v8a/libmain.so $OUT/libmain.so
"$LLVM/llvm-strip" --strip-unneeded -o $STAGE/files/lib/arm64-v8a/libopenxr_loader.so \
    $OUT/_deps/openxr-build/src/loader/libopenxr_loader.so

if [ "$MODE" = release ]; then
    "$LLVM/llvm-strip" --strip-all -o $STAGE/files/lib/arm64-v8a/libxbe_recomp.so $OUT/compiler/xbe_recomp
    "$LLVM/llvm-strip" --strip-all -o $STAGE/files/lib/arm64-v8a/libllvm_tool.so $LLVM_BUILD/bin/llvm
    mkdir -p $STAGE/files/assets/compiler/syslib
    cp -R $OUT/compiler/config $OUT/compiler/include $OUT/compiler/xdk \
        $OUT/compiler/Black.hooked.h $OUT/compiler/LLVM-LICENSE.txt $STAGE/files/assets/compiler/
    cp "$SYSLIB"/libc.so "$SYSLIB"/libm.so "$SYSLIB"/libdl.so $STAGE/files/assets/compiler/syslib/
    python3 -c '
import hashlib, pathlib, sys
h = hashlib.sha256()
root = pathlib.Path(sys.argv[1])
paths = [root / "lib/arm64-v8a/libxbe_recomp.so", root / "assets/compiler/Black.hooked.h"]
for sub in ("assets/compiler/config", "assets/compiler/include", "assets/compiler/xdk"):
    paths.extend(sorted(p for p in (root / sub).rglob("*") if p.is_file()))
for p in paths:
    h.update(str(p.relative_to(root)).encode() + b"\0" + p.read_bytes() + b"\0")
(root / "assets/compiler/abi.txt").write_text(h.hexdigest() + "\n")
' "$STAGE/files"
    (cd $STAGE/files && zip -qr ../unsigned.apk classes.dex lib assets)
else
    "$LLVM/llvm-strip" --strip-unneeded -o $STAGE/files/lib/arm64-v8a/libblack_code.so $OUT/libblack_code.so
    (cd $STAGE/files && zip -qr ../unsigned.apk classes.dex lib)
fi

"$BUILD_TOOLS/zipalign" -f -p 4 $STAGE/unsigned.apk $STAGE/aligned.apk
if [ -n "${BLACK_KEYSTORE:-}" ]; then
    [ -f "$BLACK_KEYSTORE" ] || fail "BLACK_KEYSTORE not found: $BLACK_KEYSTORE"
    KEY_ALIAS=${BLACK_KEY_ALIAS:-blackvr}
    STORE_PASS=${BLACK_STORE_PASS:-}
    KEY_PASS=${BLACK_KEY_PASS:-$STORE_PASS}
    SIGN_ARGS=(--ks "$BLACK_KEYSTORE" --ks-key-alias "$KEY_ALIAS")
    [ -n "$STORE_PASS" ] && SIGN_ARGS+=(--ks-pass "pass:$STORE_PASS")
    [ -n "$KEY_PASS" ] && SIGN_ARGS+=(--key-pass "pass:$KEY_PASS")
    "$BUILD_TOOLS/apksigner" sign "${SIGN_ARGS[@]}" --out $APK $STAGE/aligned.apk
    SIGN_DESC="release key ($KEY_ALIAS)"
else
    # the debug signing key, made once
    KEY=out/build/quest-debug.keystore  # outside $OUT, so a clean build still installs over the last
    [ -f $KEY ] || keytool -genkeypair -keystore $KEY -storepass blackvr -keypass blackvr -alias blackvr -keyalg RSA \
        -keysize 2048 -validity 10000 -dname "CN=Black VR debug" >/dev/null 2>&1
    "$BUILD_TOOLS/apksigner" sign --ks $KEY --ks-pass pass:blackvr --key-pass pass:blackvr --out $APK $STAGE/aligned.apk
    SIGN_DESC="debug key"
fi
echo "      $APK ($(du -h $APK | cut -f1), signed with $SIGN_DESC)"

if [ "$INSTALL" = 1 ]; then
    echo "[5/5] Installing on the headset"
    adb install -r $APK
else
    echo "[5/5] Not installed: tools/build-quest.sh $MODE install puts it on the headset"
fi
