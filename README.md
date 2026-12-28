# cesium-bgfx

A C++ library (static and shared) for rendering 3D globes that streams [3D Tiles](https://github.com/CesiumGS/3d-tiles)
with [cesium-native](https://github.com/CesiumGS/cesium-native) and renders them
with [bgfx](https://github.com/bkaradzic/bgfx).

- Double-precision WGS84 camera with relative-to-eye rendering
- glTF materials: metallic-roughness, normal and emissive maps, alpha mask and
  blend, `KHR_materials_unlit`, mipmapped and KTX2 textures
- Raster overlays (Cesium ion or TMS), procedural sky, aerial haze
- Picking with `EXT_structural_metadata` property lookup
- On-screen data attribution

## Build

Needs CMake 3.20+, a C++20 compiler and network access on the first configure
(dependencies are fetched; expect several GB of disk).

```sh
git clone --recursive <this repo> && cd cesium-bgfx
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

This produces `libcesium_bgfx.a` (static) and `libcesium_bgfx.so` (shared) in
the build directory. Use `-DCESIUM_BGFX_BUILD_STATIC=OFF` or
`-DCESIUM_BGFX_BUILD_SHARED=OFF` to build only one.

## Using the library

Add the repository with `add_subdirectory` (or `FetchContent`) and link a target:

```cmake
add_subdirectory(cesium-bgfx)
target_link_libraries(my_app PRIVATE cesium_bgfx::static)   # or cesium_bgfx::shared
```

```cpp
#include <cesium_bgfx/GlobeViewer.h>

int main() {
    cesium_bgfx::GlobeViewerConfig config;
    config.source.tilesetUrl = "file:///path/to/tileset.json";   // or ionAccessToken / ionAssetId
    config.applyQualityPreset(cesium_bgfx::QualityPreset::Medium);
    config.hardware.diskCache.enabled = true;
    config.display.width = 1280;
    config.display.height = 720;
    return cesium_bgfx::GlobeViewer(config).run();
}
```

`GlobeViewerConfig` groups the settings by purpose:

| Section | Controls |
| --- | --- |
| `quality` | preset (`Low`/`Medium`/`High`/`Ultra`), screen-space error, MSAA, anisotropic filtering, overlay detail |
| `hardware` | worker threads, concurrent tile requests, tile cache RAM budget, persistent disk cache, graphics backend, GPU by PCI vendor/device id |
| `display` | window title and size, fullscreen (size 0x0 = native resolution), monitor, resizable, vsync, FPS cap |
| `source` | tileset URL or Cesium ion asset and token, raster overlay |
| `lighting`, `camera` | sun, fog, ambient; initial camera target and view |
| `screenshot` | capture a PNG once loaded, then exit |

### Choosing settings for the hardware

```cpp
config.applyQualityPreset(cesium_bgfx::QualityPreset::Auto);
```

`Auto` does two things:

1. **At start-up**, it reads the CPU thread count, RAM, GPU vendor/device id and
   framebuffer size (`HardwareProbe`) and picks Low, Medium or High, plus the
   number of simultaneous tile loads and the tile cache size. Software
   rasterizers get Low, integrated Intel and mobile GPUs get Medium, discrete
   GPUs get High, and large displays or little RAM step down a tier. bgfx
   reports no VRAM size, so this is a guess from the GPU vendor. It never picks
   Ultra.
2. **While running**, `AdaptiveQualityController` holds the target frame rate
   (default: the monitor's refresh rate) by raising the screen-space error when
   frames are slow and lowering it again when there is room. With vsync on, spare
   time is invisible, so it probes a sharper step now and then and backs off if
   that costs frames.

Both parts can be used alone: `config.quality.autoDetect`,
`config.hardware.autoTune` and `config.quality.adaptive.enabled`. Explicit
values win in the viewer: `--sse`, `--msaa` and `--no-aniso` turn off the
quality auto-detection, and `--loads` and `--cache-mb` turn off the hardware
auto-tune.

`GlobeViewer` owns the window, bgfx, streaming, camera, sky and HUD. To drive
your own loop, call `initialize()`, then `renderFrame()` until it returns
false, then `shutdown()`. `camera()` and `config()` give access to the camera
and live settings. `tests/viewer_test.cpp` is the same thing behind a
command-line parser.

`cesium_bgfx::cesium_bgfx` picks the static library unless `BUILD_SHARED_LIBS`
is ON. Public headers live in `include/cesium_bgfx/`
(`#include <cesium_bgfx/BgfxContext.h>`).

- Each library embeds its own copy of bgfx. An application that calls bgfx
  directly (as the viewer does) should link the static library, so there is one
  bgfx instance.
- Compiled shaders are found via `BgfxContext::setShaderDirectory()`; it
  defaults to the build directory, so call it when shipping the shaders
  elsewhere.

## Run the test viewer

The viewer (`tests/viewer_test.cpp`) is an interactive program that exercises the
library end to end. It needs a window and a GPU, so `ctest` does not run it.

```sh
export CESIUM_ION_TOKEN=<your token>
./build/cesium-bgfx-viewer                                    # Google Photorealistic 3D Tiles
./build/cesium-bgfx-viewer --url file:///path/to/tileset.json # any 3D Tileset, no token
./build/cesium-bgfx-viewer --help                             # every option, by section
./build/cesium-bgfx-viewer --quality medium --disk-cache --fullscreen
```

Quality defaults favour detail over speed: a 1920x1080 window, screen-space
error 8 (cesium-native and CesiumJS default to 16, and CesiumJS also lowers
detail toward the horizon), the highest MSAA the GPU supports up to 16x, and
anisotropic texture filtering. On a slow GPU or connection, try
`--sse 16 --msaa 4`.

For reproducible comparisons, `--screenshot out.png` saves a frame once the
view has finished loading and exits; `--heading` and `--pitch` fix the camera.

Shaders are loaded from the build directory, so the binary is not relocatable.

## Controls

| Input | Action |
| --- | --- |
| Left drag, `WASD` / arrows | Pan |
| Right or middle drag, Shift + left drag | Orbit |
| Scroll, `Q` / `E` | Zoom |
| Left click, `P` | Pick |
| `[` `]` / `-` `=` | Sun azimuth / elevation |
| `R` | Reset view |
| `Esc` | Quit |

## Known limitations

- The camera orbits a point on the ellipsoid, not on the terrain, so it cannot
  get close to high ground and can pass below it.
- Only triangle-list primitives are drawn.
- All textures of a material use the base color texture's UV set.
- Normal maps are ignored on meshes without tangents.
- Picking tests every triangle of the visible tiles and reads feature IDs from
  vertex attributes only (not feature ID textures).
