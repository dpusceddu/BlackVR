#!/usr/bin/env bash
# Meta Quest build from source: tools/build-quest.sh [install]
# Builds the recompiler for this computer, the game's code from assets/default.xbe, both libraries for the headset and
# an APK carrying them; "install" puts it on the headset connected over USB. Needs the Android SDK (a platform and
# build-tools) with an NDK, a JDK, cmake and ninja. The game itself goes on the headset separately: see the README.
set -euo pipefail
cd "$(dirname "$0")/.."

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
APK=$OUT/black-vr.apk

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

echo "[3/5] Game and game code for the headset"
if [ ! -f $OUT/build.ninja ]; then
    cmake -S . -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
        -DCMAKE_C_FLAGS=-march=armv8.2-a -DCMAKE_CXX_FLAGS=-march=armv8.2-a \
        -DXBE_HOST_RECOMP="$PWD/$HOST/compiler/xbe_recomp" \
        -DXBE_SHADERC="$PWD/$SHADERC/libshaderc/libshaderc_combined.a" \
        -DXBE_SHADERC_INCLUDE="$PWD/$SHADERC_SRC/libshaderc/include" >/dev/null
fi
ninja -C $OUT Black Black_so

echo "[4/5] APK"
STAGE=$OUT/apk
rm -rf $STAGE && mkdir -p $STAGE/classes $STAGE/dex $STAGE/files/lib/arm64-v8a
javac -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$ANDROID_JAR" -d $STAGE/classes \
    $(find $OUT/_deps/sdl3-src/android-project/app/src/main/java android/src -name '*.java')
"$BUILD_TOOLS/d8" --release --min-api $API --lib "$ANDROID_JAR" --output $STAGE/dex $(find $STAGE/classes -name '*.class')
"$BUILD_TOOLS/aapt2" link --manifest android/AndroidManifest.xml -I "$ANDROID_JAR" --min-sdk-version $API \
    --target-sdk-version $API -o $STAGE/unsigned.apk
cp $STAGE/dex/classes.dex $STAGE/files/
for lib in $OUT/libmain.so $OUT/libblack_code.so $OUT/_deps/openxr-build/src/loader/libopenxr_loader.so; do
    "$LLVM/llvm-strip" --strip-unneeded -o $STAGE/files/lib/arm64-v8a/"$(basename $lib)" $lib
done
(cd $STAGE/files && zip -qr ../unsigned.apk classes.dex lib)
"$BUILD_TOOLS/zipalign" -f -p 4 $STAGE/unsigned.apk $STAGE/aligned.apk
# the debug signing key, made once
KEY=out/build/quest-debug.keystore  # outside $OUT, so a clean build still installs over the last
[ -f $KEY ] || keytool -genkeypair -keystore $KEY -storepass blackvr -keypass blackvr -alias blackvr -keyalg RSA \
    -keysize 2048 -validity 10000 -dname "CN=Black VR debug" >/dev/null 2>&1
"$BUILD_TOOLS/apksigner" sign --ks $KEY --ks-pass pass:blackvr --key-pass pass:blackvr --out $APK $STAGE/aligned.apk
echo "      $APK ($(du -h $APK | cut -f1))"

if [ "${1:-}" = install ]; then
    echo "[5/5] Installing on the headset"
    adb install -r $APK
else
    echo "[5/5] Not installed: tools/build-quest.sh install puts it on the headset"
fi
