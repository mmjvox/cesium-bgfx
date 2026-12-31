#!/usr/bin/env bash
# Cross-compiles the cesium-bgfx viewer for Android (arm64-v8a) as libmain.so.
#
#   ANDROID_NDK_HOME   NDK root (r27 tested). Also needed by vcpkg inside cesium-native.
#   HOST_SHADERC       a shaderc built for THIS machine (see README.md)
#   BUILD_DIR          output directory (default: ~/android-build/arm64; avoid a tmpfs /tmp)
#   JOBS               parallel jobs (default 4; a high value can get the compiler killed by the OOM killer)
#   NATIVE_SRC         optional existing cesium-native checkout (FETCHCONTENT_SOURCE_DIR_CESIUM_NATIVE)
#   SHADER_DIR         where the shaders live ON THE DEVICE; the APK overrides it at run time,
#                      so the default is fine for the example
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
: "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME to the NDK root}"
: "${HOST_SHADERC:?set HOST_SHADERC to a host-built shaderc executable}"
BUILD_DIR="${BUILD_DIR:-$HOME/android-build/arm64}"
JOBS="${JOBS:-4}"

extra=()
[[ -n "${NATIVE_SRC:-}" ]] && extra+=("-DFETCHCONTENT_SOURCE_DIR_CESIUM_NATIVE=$NATIVE_SRC")

mkdir -p "$BUILD_DIR"
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-31 \
    -DCMAKE_BUILD_TYPE=Release \
    -DCESIUM_BGFX_BUILD_SHARED=OFF \
    -DCESIUM_BGFX_HOST_SHADERC="$HOST_SHADERC" \
    "${extra[@]}"
cmake --build "$BUILD_DIR" --target cesium-bgfx-viewer -j"$JOBS"
echo "Built $BUILD_DIR/libmain.so"
