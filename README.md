# cesium-bgfx

A small 3D globe viewer that streams [3D Tiles](https://github.com/CesiumGS/3d-tiles)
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

## Run

```sh
export CESIUM_ION_TOKEN=<your token>
./build/cesium-bgfx                                    # Google Photorealistic 3D Tiles
./build/cesium-bgfx --url file:///path/to/tileset.json # any 3D Tileset, no token
./build/cesium-bgfx --help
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
