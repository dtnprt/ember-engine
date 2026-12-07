#!/bin/sh
# Android APK without Gradle: SDL2 (CMake + NDK), the engine as libmain.so, SDL's Java glue + android/ (javac, d8),
# resources (aapt2), signed with a local debug key (apksigner).
#   make android        or   tools/build_android.sh
# Needs: Android SDK (ANDROID_HOME, default ~/Android/Sdk) with an NDK, build-tools and a platform; JDK; cmake;
# python3, curl (downloads SDL2 once into build-android/). Output: build-android/ember.apk
# RAM: compiles with JOBS (default 2) parallel jobs.
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)
SDK=""                                     # the first SDK that has an NDK and a platform
for d in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk" /opt/android-sdk; do
    if [ -n "$d" ] && ls -d "$d"/ndk/* > /dev/null 2>&1 && ls -d "$d"/platforms/android-* > /dev/null 2>&1; then SDK=$d; break; fi
done
[ -n "$SDK" ] || { echo "no Android SDK with an NDK and a platform found (set ANDROID_HOME)"; exit 1; }
NDK=${ANDROID_NDK:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
PLATFORM=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)
SDL_VER=2.32.10
API=21
JOBS=${JOBS:-2}
ABIS=${ABIS:-"arm64-v8a armeabi-v7a x86_64"}
OUT=$ROOT/build-android
SDL=$OUT/SDL2-$SDL_VER
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
mkdir -p "$OUT"
echo "SDK $SDK  NDK $NDK  build-tools $BT  platform $PLATFORM"

if [ ! -d "$SDL" ]; then
    curl -fsSL "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL2-$SDL_VER.tar.gz" | tar xz -C "$OUT"
fi

APK=$OUT/apk
rm -rf "$APK" && mkdir -p "$APK/lib" "$APK/assets/data" "$APK/classes" "$APK/res"

for ABI in $ABIS; do
    case $ABI in
        arm64-v8a)   TRIPLE=aarch64-linux-android ;;
        armeabi-v7a) TRIPLE=armv7a-linux-androideabi ;;
        x86_64)      TRIPLE=x86_64-linux-android ;;
        x86)         TRIPLE=i686-linux-android ;;
    esac
    B=$OUT/sdl-$ABI
    if [ ! -f "$B/libSDL2.so" ]; then
        cmake -S "$SDL" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
            -DANDROID_ABI=$ABI -DANDROID_PLATFORM=android-$API -DCMAKE_BUILD_TYPE=Release \
            -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF > "$B.log" 2>&1 || { tail -20 "$B.log"; exit 1; }
        cmake --build "$B" -j "$JOBS" >> "$B.log" 2>&1 || { tail -20 "$B.log"; exit 1; }
    fi
    mkdir -p "$APK/lib/$ABI"
    cp "$B/libSDL2.so" "$APK/lib/$ABI/"
    # the engine + Lua as libmain.so (SDL_main is the entry point)
    "$TC/${TRIPLE}${API}-clang" -O2 -std=gnu99 -fPIC -shared -w -DNDEBUG -I"$SDL/include" -I"$B/include" -I"$B/include-config-release" \
        -o "$APK/lib/$ABI/libmain.so" src/*.c third_party/lua/*.c -L"$B" -lSDL2 -llog -landroid -lm -Wl,--no-undefined
    "$TC/llvm-strip" "$APK/lib/$ABI/libmain.so"
    echo "built $ABI"
done

# data: symbol maps (offsets and names only) and their list for the copy at first start
cp data/*.map data/*.refs "$APK/assets/data/"
(cd "$APK/assets/data" && ls > index.txt)

# Java: SDL glue + our activities
JAVA_SRC=$(find "$SDL/android-project/app/src/main/java" android/src -name '*.java')
javac -nowarn --release 11 -classpath "$PLATFORM/android.jar" -d "$APK/classes" $JAVA_SRC 2>&1 | grep -v "^Note:" || true
"$BT/d8" --min-api $API --lib "$PLATFORM/android.jar" --output "$APK" $(find "$APK/classes" -name '*.class')

# resources: strings + launcher icon from assets/icon.png
mkdir -p "$APK/resin/mipmap-xxxhdpi"
cp -r android/res/* "$APK/resin/"
cp assets/icon.png "$APK/resin/mipmap-xxxhdpi/ic_launcher.png"
"$BT/aapt2" compile --dir "$APK/resin" -o "$APK/res.zip"
"$BT/aapt2" link -o "$APK/base.apk" -I "$PLATFORM/android.jar" --manifest android/AndroidManifest.xml \
    -A "$APK/assets" "$APK/res.zip" --min-sdk-version $API --target-sdk-version 34
(cd "$APK" && python3 -c '
import os, sys, zipfile
with zipfile.ZipFile("base.apk", "a", zipfile.ZIP_DEFLATED) as z:
    z.write("classes.dex")
    for d, _, fs in os.walk("lib"):
        for f in sorted(fs): z.write(os.path.join(d, f))
')
"$BT/zipalign" -f -p 4 "$APK/base.apk" "$APK/aligned.apk"

# a local debug key (not part of the repository)
KS=$OUT/debug.keystore
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android -alias ember \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=ember-engine debug" > /dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android --ks-key-alias ember \
    --out "$OUT/ember.apk" "$APK/aligned.apk"
"$BT/apksigner" verify "$OUT/ember.apk"
ls -la "$OUT/ember.apk"
