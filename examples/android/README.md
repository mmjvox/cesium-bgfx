# Android example

The globe viewer (`tests/viewer_test.cpp`) as an Android app: an SDL3 activity that loads the
viewer as `libmain.so`, packaged into an APK with the plain SDK tools (no Gradle). It renders
with **Vulkan** on arm64-v8a, Android 12 (API 31) or newer.

```
build.sh                   cross-compiles libmain.so (+ libSDL3.so) with the NDK
make_apk.sh                packs libs, shaders, sample data and the Java activity into a signed APK
AndroidManifest.xml        INTERNET permission, fullscreen SDL activity
java/.../MainActivity.java SDLActivity plus the control panel (token, quality, resolution, camera, scene, clock)
args.example.txt           run-time options for use without the panel (adb)
```

## Requirements

- Android SDK with build-tools and a platform (`ANDROID_HOME`, default `~/Android/Sdk`) and NDK r27
  (`ANDROID_NDK_HOME`); JDK 11+, `zip`, `cmake`, `ninja`.
- A **host** `shaderc` (the one for this machine, not Android). The build compiles the shaders on the
  host, so the cross-built `shaderc` is useless. Build it from a normal desktop build:
  `cmake -S . -B build && cmake --build build --target shaderc`, then use
  `build/external/bgfx.cmake/cmake/bgfx/shaderc` (the path can differ; `find build -name shaderc -type f`).
  Use a current one: an old `shaderc` fails on newer shaders.

## Build and install

```sh
export ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/27.2.12479018
export HOST_SHADERC=$PWD/build/external/bgfx.cmake/cmake/bgfx/shaderc
examples/android/build.sh          # first configure takes ~10 minutes (cesium-native dependencies)
examples/android/make_apk.sh
adb install -r ~/android-build/arm64/cesium-bgfx-viewer.apk
```

`build.sh` also reads `BUILD_DIR` (default `~/android-build/arm64`; do not use a RAM-backed `/tmp`, the
build is several GB), `JOBS` (default 4; a high value can get the compiler killed when memory runs out)
and `NATIVE_SRC` (an existing cesium-native checkout, for when the fetch fails).

## Run

Open the app. The viewer streams Google Photorealistic 3D Tiles from Cesium ion, so it needs an access
token. Tap the round **☰** button (top right) to open the panel:

- **Cesium ion access token**: paste it (or use **Paste** to take it from the clipboard), then tap **Load**.
  The token is kept in the app's private storage; **Remove token** deletes it. **Show token** unmasks the field.
  The panel opens on its own on the first run.
- **Load** saves the settings and restarts the viewer, because the native viewer reads its options once at
  start-up. It writes them to the app's `files/args.txt`.
- **Cesium ion asset ID** (optional): another tileset instead of Google Photorealistic 3D Tiles.
- **Extra viewer options** (optional): any viewer option, e.g. `--lon 2.29 --lat 48.86 --sse 24`
  (`cesium-bgfx-viewer --help` lists them). `--czml @DATA@/satellite.czml` loads the bundled sample data.
- **Quality**: Auto / Low / Medium / High / Ultra, applied immediately and remembered for the next Load.
- **Resolution**: the viewer renders at a fraction of the screen size, which the system scales up. This is the
  main lever for the frame rate on a phone (see Notes). Applied immediately and remembered.
- **Camera** (Home, Zoom +/−, Track), **Scene** (3D, 2D, Columbus), **Sun** (azimuth, elevation) and **Clock**
  (Play/Pause, Slower, Faster, Reverse): these send the viewer's keyboard shortcuts. Zoom and sun buttons
  act while held.

Touch gestures work on the globe itself: drag to spin, pinch to zoom, tap to pick.

The app writes its output to `files/viewer.log` in its external files directory, readable with
`adb shell cat /sdcard/Android/data/org.cesium.bgfx.viewer/files/viewer.log`.

Without the panel (scripts, CI) put the options in `/sdcard/Android/data/org.cesium.bgfx.viewer/files/args.txt`
(see `args.example.txt`). The panel's own `args.txt` takes precedence once you have used **Load**.

## Notes

- **Use `--renderer vk`.** The shaders are desktop GLSL; bgfx's OpenGL ES backend fails to compile them.
- **Do not combine `--imagery-osm` with the Google tiles**: the draped map layer hides them behind a flat colour.
- **Speed.** At full resolution the Adreno GPU used for testing was fill-rate bound (about 12 fps at 2400x1006).
  `MainActivity` renders at half resolution by default (about 50 fps) and the system scales it up. Change it
  with the **Resolution** slider (100% = full resolution).
- **HTTPS.** The bundled curl has no CA store on Android: the app builds a PEM bundle from the system
  certificates at start-up and passes it through `CESIUM_BGFX_CA_FILE`. Likewise the shaders are unpacked from
  the APK to the app's private storage and found through `CESIUM_BGFX_SHADER_DIR`.
- The APK is signed with the Android debug key (`~/.android/debug.keystore`, created if missing). It is a
  test app, not a release build.
- Known problems: `c-api-test` crashes inside the Adreno Vulkan driver (`vkCreateGraphicsPipelines`), and the
  tests that open an SDL window (`thread-safety-test`, `runtime-settings-test`) cannot run as command-line
  programs on Android.
