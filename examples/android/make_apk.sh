#!/usr/bin/env bash
# Packages the viewer into a signed APK with the Android SDK tools (no Gradle).
# Run build.sh first.
#
#   BUILD_DIR     the build directory used by build.sh (default: ~/android-build/arm64)
#   ANDROID_HOME  Android SDK (default: ~/Android/Sdk)
#   OUT           output APK (default: $BUILD_DIR/cesium-bgfx-viewer.apk)
#   KEYSTORE      signing keystore (default: ~/.android/debug.keystore, created if missing)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$HOME/android-build/arm64}"
SDK="${ANDROID_HOME:-$HOME/Android/Sdk}"
OUT="${OUT:-$BUILD_DIR/cesium-bgfx-viewer.apk}"
KEYSTORE="${KEYSTORE:-$HOME/.android/debug.keystore}"

BT="$(ls -d "$SDK"/build-tools/*/ | sort -V | tail -1)"
AJAR="$(ls -d "$SDK"/platforms/android-*/ | sort -V | tail -1)android.jar"
NDK="${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME}"
STRIP="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
SDL_SRC="$BUILD_DIR/_deps/sdl3-src"
SDL_JAVA="$SDL_SRC/android-project/app/src/main/java/org/libsdl/app"
[[ -f "$BUILD_DIR/libmain.so" ]] || { echo "missing $BUILD_DIR/libmain.so: run build.sh first" >&2; exit 1; }

W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
mkdir -p "$W"/{assets/shaders,assets/tests,lib/arm64-v8a,classes}

# Assets: compiled shaders + sample data, plus the manifest the app unpacks at start-up.
cp -r "$BUILD_DIR/shaders/glsl" "$BUILD_DIR/shaders/spirv" "$W/assets/shaders/"
cp -r "$ROOT/tests/data" "$W/assets/tests/"
(cd "$W/assets" && find shaders tests -type f | sort > manifest.txt)

# Native libraries (stripped: the debug info makes libmain.so hundreds of MB).
"$STRIP" -o "$W/lib/arm64-v8a/libmain.so" "$BUILD_DIR/libmain.so"
"$STRIP" -o "$W/lib/arm64-v8a/libSDL3.so" "$BUILD_DIR/_deps/sdl3-build/libSDL3.so"

# Java: SDL's activity + ours, to dex.
javac -nowarn --release 8 -cp "$AJAR" -d "$W/classes" "$SDL_JAVA"/*.java "$HERE"/java/org/cesium/bgfx/viewer/*.java 2>&1 | grep -v -E '^Note|warning' || true
"$BT/d8" --min-api 31 --lib "$AJAR" --output "$W" $(find "$W/classes" -name '*.class')

# Resources/manifest, then add dex, assets and libs.
"$BT/aapt2" link -o "$W/base.apk" -I "$AJAR" --manifest "$HERE/AndroidManifest.xml"
(cd "$W" && cp base.apk unsigned.apk && zip -q -r unsigned.apk classes.dex assets && zip -q -0 -r unsigned.apk lib)
"$BT/zipalign" -f -p 4 "$W/unsigned.apk" "$W/aligned.apk"

if [[ ! -f "$KEYSTORE" ]]; then
    mkdir -p "$(dirname "$KEYSTORE")"
    keytool -genkeypair -keystore "$KEYSTORE" -storepass android -keypass android -alias androiddebugkey \
        -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
fi
"$BT/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android --key-pass pass:android --out "$OUT" "$W/aligned.apk"
echo "Built $OUT"
