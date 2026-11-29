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
SHADERC=out/build/quest-shaderc
APK=$OUT/black-vr.apk

fail() {
    echo "BUILD FAILED. $1" >&2
    exit 1
}
[ -f assets/default.xbe ] || fail "Put the game's default.xbe in assets (tools/prepare_assets.py extracts it from an ISO)."
[ -d "$NDK" ] || fail "No Android NDK under $SDK/ndk; set ANDROID_NDK_HOME."
[ -f "$ANDROID_JAR" ] && [ -d "$BUILD_TOOLS" ] || fail "No Android platform or build-tools under $SDK."
for tool in cmake ninja javac keytool; do
    command -v $tool >/dev/null || fail "$tool is missing."
done
LLVM=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)

echo "[1/5] Recompiler for this computer"
[ -f $HOST/build.ninja ] || cmake -S . -B $HOST -G Ninja -DCMAKE_BUILD_TYPE=Release -DXBE_TOOLS_ONLY=ON >/dev/null
ninja -C $HOST xbe_recomp >/dev/null

echo "[2/5] shaderc for the headset"
if [ ! -f $SHADERC/obj/local/arm64-v8a/libshaderc_combined.a ]; then
    abs=$PWD/$SHADERC
    (cd "$NDK/sources/third_party/shaderc" &&
        "$NDK/ndk-build" -j"$(getconf _NPROCESSORS_ONLN)" NDK_PROJECT_PATH=. APP_BUILD_SCRIPT=Android.mk \
            APP_STL=c++_static APP_ABI=arm64-v8a APP_PLATFORM=android-$API NDK_OUT="$abs/obj" NDK_LIBS_OUT="$abs/libs" \
            libshaderc_combined >/dev/null)
fi

echo "[3/5] Game and game code for the headset"
if [ ! -f $OUT/build.ninja ]; then
    cmake -S . -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DANDROID_STL=c++_static \
        -DCMAKE_C_FLAGS=-march=armv8.2-a -DCMAKE_CXX_FLAGS=-march=armv8.2-a \
        -DXBE_HOST_RECOMP="$PWD/$HOST/compiler/xbe_recomp" \
        -DXBE_SHADERC="$PWD/$SHADERC/obj/local/arm64-v8a/libshaderc_combined.a" \
        -DXBE_SHADERC_INCLUDE="$NDK/sources/third_party/shaderc/libshaderc/include" >/dev/null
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
# a key of this build tree's own, kept so a rebuild installs over the last
KEY=$OUT/debug.keystore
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
