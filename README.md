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
- Vector data and entities: polylines, polygons, billboards, SDF text labels and
  glTF models, draped onto terrain / 3D Tiles; GeoJSON, KML and CZML loaders
- Time-dynamic simulation: a leap-second-aware `JulianDate`, a simulation
  `Clock`, sampled positions (linear / Lagrange / Hermite), time-dynamic CZML,
  paths, a camera that tracks an entity, GPU particle systems and a Sun that
  follows the clock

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
    // The application creates the window (see "Windows" below).
    std::shared_ptr<cesium_bgfx::Window> window = MyWindow::create(config.display);
    return cesium_bgfx::GlobeViewer(config, window).run();
}
```

### Windows

The library has no windowing dependency: it draws into a `cesium_bgfx::Window`
that the application implements on top of SDL, Qt, a native window, etc. The
interface (`include/cesium_bgfx/Window.h`) has four functions:

| Function | Purpose |
| --- | --- |
| `nativeHandle()` | HWND / NSWindow / X11 window and display / Wayland surface and display, for bgfx |
| `size()` | window size (mouse units) and framebuffer size (pixels) |
| `pumpEvents(InputController&)` | handle pending events once per frame and forward mouse, key and focus events to the input controller; return false when the window should close |
| `applyDisplay(previous, next)` | apply a changed title, size, fullscreen, monitor or resizable flag at run time (optional) |

`tests/SdlWindow.h` is a complete SDL3 implementation for Windows, macOS, X11 and
Wayland, including the SDL-to-`Key` mapping. SDL3 is only used by the tests: CMake
uses a system SDL3 if present and fetches it otherwise, and nothing in
`src/` or `include/` includes it.

`GlobeViewerConfig` groups the settings by purpose:

| Section | Controls |
| --- | --- |
| `quality` | preset (`Low`/`Medium`/`High`/`Ultra`), screen-space error, MSAA, anisotropic filtering, overlay detail |
| `hardware` | worker threads, concurrent tile requests, tile cache RAM budget, persistent disk cache, graphics backend, GPU by PCI vendor/device id |
| `display` | window title and size, fullscreen (size 0x0 = native resolution), monitor, resizable, vsync, FPS cap |
| `source` | tileset URL or Cesium ion asset and token, raster overlay |
| `lighting`, `camera` | sun, fog, ambient; initial camera target and view |
| `screenshot` | capture a PNG once loaded, then exit |

### Changing settings while running

Every setting can be changed on a running viewer, from any thread:

```cpp
viewer.setQualityPreset(cesium_bgfx::QualityPreset::Low);

auto display = viewer.config().display;
display.fullscreen = true;
display.width = display.height = 0;          // native resolution
viewer.setDisplay(display);

auto hw = viewer.config().hardware;
hw.workerThreads = 4;
hw.diskCache.enabled = true;
viewer.setHardware(hw);
```

Setters are thread-safe. bgfx and the window must stay on one thread (the
"render thread": the one calling `initialize()` and `renderFrame()`), so a setter
called from another thread queues the change and returns at once; the render
thread applies it at the start of its next frame. Changes from several threads
combine in order. On the render thread, between frames, a setter applies
immediately and returns whether that worked. `config()` and `cameraView()`
return snapshots, and `setCameraView()` and `requestQuit()` work from any
thread. Only `initialize()`, `renderFrame()`, `run()`, `shutdown()` and
`camera()` are render-thread only.

`setConfig`, `setQuality`, `setQualityPreset`, `setHardware`, `setDisplay`,
`setSource`, `setLighting` and `setScreenshot` compare the new values with the
current ones and change only what differs. `config()` returns a copy, so a change
never silently does nothing.

| Change | What happens |
| --- | --- |
| lighting, FPS cap, camera view | Applied immediately |
| screen-space error, descendant limit, tile loads, tile cache size | Set on the live tileset |
| MSAA, anisotropic filtering, vsync, window size, fullscreen, monitor, title | Set on the live window and swap chain |
| worker threads | The thread pool grows or shrinks (running tasks finish first) |
| overlay source or detail | The overlay is re-created |
| tileset source, disk cache | The tileset is re-created and tiles reload (from the disk cache if enabled) |
| renderer or GPU | Graphics are restarted on the same window; the camera view is kept |

In the viewer, `F` toggles fullscreen, `V` vsync, `C` the disk cache, and `0`-`4`
choose the quality preset (Auto, Low, Medium, High, Ultra). These keys, like every
other control, can be remapped or disabled (see [Controls](#controls)).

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

Auto-detected values become ordinary settings once chosen, so a later
`setHardware()` or `setQuality()` is not overridden. Both parts can be used alone: `config.quality.autoDetect`,
`config.hardware.autoTune` and `config.quality.adaptive.enabled`. Explicit
values win in the viewer: `--sse`, `--msaa` and `--no-aniso` turn off the
quality auto-detection, and `--loads` and `--cache-mb` turn off the hardware
auto-tune.

`GlobeViewer` owns bgfx, streaming, camera, input, sky and HUD, and draws into the window you pass. To drive
your own loop, call `initialize()`, then `renderFrame()` until it returns
false (it pumps the window's events itself), then `shutdown()`. `camera()` and `input()`
give access to the camera and input controller, and `config()`
shows the current settings. `tests/viewer_test.cpp` is the same thing behind a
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

## Vector data and entities

`GlobeViewer::entities()` (an `EntityManager`) holds plain-data entities. It is
thread-safe, works before `initialize()`, and the entities survive graphics
restarts; the render thread builds the GPU objects at the start of each frame
and destroys them when an entity is removed or on `shutdown()`.

```cpp
cesium_bgfx::GlobeViewer viewer(config, window);

// A file (GeoJSON, KML or CZML, detected from the name) as one layer.
cesium_bgfx::VectorSource source;
source.path = "parks.geojson";
source.defaults.heightMode = cesium_bgfx::HeightMode::ClampToGround;
auto loaded = viewer.addVectorSource(source);            // loaded.layerId, loaded.errors, ...
viewer.setVectorSourceVisible(loaded.layerId, false);
viewer.removeVectorSource(loaded.layerId);

// Or entities built by hand.
cesium_bgfx::Entity e;
e.id = "tower";
e.position.value = {2.2945, 48.8584, 0.0};              // lon, lat, height
e.billboard = cesium_bgfx::BillboardGraphics{};         // "builtin:pin" by default
e.billboard->heightMode = cesium_bgfx::HeightMode::ClampToGround;
e.label = cesium_bgfx::LabelGraphics{};
e.label->text = "Eiffel Tower";
viewer.addEntity(e);

viewer.setPickCallback([](const cesium_bgfx::PickResult& pick) {
    if (!pick.entityId.empty()) { /* pick.entityName, pick.metadata = the entity's properties */ }
});
```

- **Graphics**: `PolylineGraphics` (pixel width, colour, opacity, solid / dashed /
  glow), `PolygonGraphics` (triangulated fill with holes, outline),
  `BillboardGraphics` (built-in marker, image file or `data:` URI; anchors,
  pixel offset, scale by distance), `LabelGraphics` (signed-distance-field text
  with outline; TrueType font found on the system, else a built-in bitmap
  font), `ModelGraphics` (a `.glb` or self-contained `.gltf`, placed by
  lon / lat / height and heading / pitch / roll).
- **Height modes**: `Absolute` (ellipsoid height), `ClampToGround`,
  `RelativeToGround`. Draped geometry is sampled against the tiles that are
  currently rendered (ray casts through `TilePicker`) and follows them as they
  refine, at most once every 1.5 s. Z-fighting is avoided by pulling the
  geometry towards the eye in the vertex shader. Lines are densified and
  polygons subdivided (within a vertex budget) so they follow the surface.
- **Declutter**: labels (and billboards with `declutter = true`) hide each other
  when they overlap; the nearer one wins.
- **Picking**: the Pick action tests entities first (billboards and labels, then
  lines and models, then polygons), unless terrain or buildings are in front.
  `EntityPicker` does the same without a GPU.
- **CZML**: see [Time-dynamic simulation](#time-dynamic-simulation-4d) for the
  clock, sampled positions, orientation, availability and paths.

The desktop viewer opens a small **control window** beside the globe (the same panel as the
[Android example](examples/android)): paste a Cesium ion token and **Load** it (live, no restart; **Remember
token** keeps it in a file only you can read, `~/.config/cesium-bgfx/viewer-token.txt`), pick the quality
preset and scene mode (3D / 2D / Columbus), go to a longitude / latitude, move the camera and sun, and run
the clock. F10 in the viewer window shows or hides it, `--no-panel` leaves it out, and it never opens for
`--screenshot` or `--offscreen` runs. It is Dear ImGui drawn with SDL's software renderer in a second window,
so it does not touch the viewer's graphics context. It is fetched with CMake (`FetchContent`) when the viewer is
built; configure with `-DCESIUM_BGFX_VIEWER_PANEL=OFF` to build without it (for example offline).

Try it with the viewer (`tests/data` has one sample of each format):

```sh
./build/cesium-bgfx-viewer --geojson tests/data/sample.geojson --clamp
./build/cesium-bgfx-viewer --kml tests/data/sample.kml --czml tests/data/sample.czml
./build/cesium-bgfx-viewer --model ship.glb --model-scale 5 --lon 4.9 --lat 52.37
```

## Time-dynamic simulation (4D)

`GlobeViewer` owns a simulation `Clock`; everything that changes with time
reads it once per frame.

```cpp
using namespace cesium_bgfx;

viewer.addVectorSource({.format = VectorFormat::Czml, .path = "tests/data/aircraft.czml", .layerId = "flights"});
// ^ a CZML "document" clock (interval, currentTime, multiplier, range) is applied
//   and starts the clock; VectorSource::applyClock = false leaves the clock alone.

viewer.setCurrentTime(*JulianDate::parseIso8601("2024-06-01T18:10:00Z"));
viewer.setClockMultiplier(60.0);          // 60 simulation seconds per real second; < 0 rewinds; 0 pauses
viewer.setClockRange(ClockRange::LoopStop); // Unbounded, Clamped (stop at the ends) or LoopStop (wrap)
viewer.setShouldAnimate(true);
viewer.setTrackedEntity("flights/aircraft"); // the camera follows it; orbit and zoom still work

LightingSettings lighting = viewer.config().lighting;
lighting.sunFromClock = true;             // sky and tile lighting follow the Sun at the clock's time
viewer.setLighting(lighting);
```

All the clock setters and `setTrackedEntity()` work from any thread and take
effect at once (`Clock` has its own mutex; the render thread ticks it once per
frame, ignoring stalls over half a second).

- **`JulianDate`**: a whole Julian day number plus seconds of day in `double`
  on the continuous TAI scale, so differences are true elapsed time (leap
  seconds 1972-2017 included) and microseconds survive in any epoch. ISO 8601
  parsing (zones, ordinal dates, `:60` leap seconds), Gregorian / Unix
  conversion and arithmetic. `TimeInterval` / `TimeIntervalCollection` give
  availability.
- **`SampledProperty<T>`** (any `double`-like or `glm::dvec*` value),
  **`SampledPositionProperty`** (ECEF or cartographic space, with the
  antimeridian handled), **`SampledQuaternionProperty`** (slerp) and
  **`VelocityOrientationProperty`** (heading and pitch from the direction of
  travel): `Linear`, `Lagrange` (degree up to 15) and `Hermite` (uses sample
  velocities, e.g. CZML `cartesianVelocity`, or estimates them) interpolation,
  `None` / `Hold` / `Extrapolate` before and after the data (with a maximum
  duration) and availability intervals. Evaluation is allocation-free. With
  60 s samples of a 400 km orbit the midpoint error is about 4 km linear,
  3 m Lagrange-3, 3 mm Lagrange-5, and 0.4 m Hermite-3 with velocities
  (`time-dynamic-test` measures this).
- **CZML**: `document.clock`, `availability` (string or array), `position`
  (`cartographicDegrees` / `cartographicRadians` / `cartesian` /
  `cartesianVelocity`; times from `epoch` or ISO strings; interpolation and
  extrapolation settings; several intervals merge), `orientation`
  (`unitQuaternion`, `velocityReference`) and `path` (`leadTime`, `trailTime`,
  `width`, `resolution`, solid or glow material). A sampled position becomes
  `Entity::positionProperty`; the rest map to `Entity::availabilityIntervals`,
  `orientation` and `path`. The same fields can be set from code.
- **Paths**: `PathGraphics` draws the entity's track from `trailTime` ago to
  `leadTime` ahead as a screen-width polyline rebuilt every frame in a transient
  vertex buffer (no persistent GPU resources). The points sit on a grid fixed to
  the data, so the path does not shimmer as time passes; `fadeTrail` fades the
  old end.
- **Tracked entity camera**: `setTrackedEntity()` flies over to the entity and
  then keeps the camera's distance, heading and pitch in the entity's local
  East-North-Up frame as it moves. Orbit / tilt and zoom act on the entity;
  pan and spin are off. An empty id or `setCameraView()` lets go.
- **Particle systems**: `ParticleSystemGraphics` on an entity (static or
  time-dynamic) or at a fixed WGS84 position (an entity with only a position and
  a particle system). Emission rate, lifetime range, start / end colour and
  size, speed, emission cone, gravity, wind, spawn box, alpha or additive
  blending. They are simulated entirely in the vertex shader: each particle's
  state is a closed-form function of its age, so only about a dozen uniforms
  change per frame and one draw call renders up to 8192 camera-facing soft
  discs. Particles follow the clock (pause freezes them, a negative multiplier
  runs them backwards) or real time (`ParticleTimeSource::Wall`), and are left
  behind by a moving emitter.
- **Sun**: `sunDirectionEcef(JulianDate)` (about 0.01 degrees) is used for the sky and
  the tile lighting when `LightingSettings::sunFromClock` is on.

Try it (`CESIUM_ION_TOKEN` for the imagery, or `--url` for another tileset):

```sh
./build/cesium-bgfx-viewer --czml tests/data/aircraft.czml --track aircraft --exhaust --sun-from-clock
./build/cesium-bgfx-viewer --czml tests/data/satellite.czml --dist 20000000 --pitch -90 --lon -30
./build/cesium-bgfx-viewer --smoke --lon -122.4194 --lat 37.7749 --dist 600 --pitch -8
```

`Space` pauses, `.` / `,` change the speed, `\` reverses time, `T` follows the
last picked entity.

## 3D Tiles styling, point clouds, clipping and imagery layers

**Styling.** `viewer.setStyle(json)` (or `config.style.json`) applies a CesiumJS-style `Cesium3DTileStyle` to the main tileset:
`${property}`, arithmetic, boolean logic, `conditions`, `color()`, `rgb()`, `rgba()`, `hsl()`, `hsla()`,
`vec2/3/4` maths, `regExp()` with `=~`, `defines`, `meta`. `color`, `show` and `pointSize` are evaluated per feature
(property-table row) and uploaded as a lookup texture that the vertex shader reads, so a new style updates the
loaded tiles over the next frames (time-sliced, 4 ms a frame) without reloading them. The parser and evaluator
(`Cesium3DTileStyle.h`) work without a GPU. Not supported: `isExactClass` / `isClass` / `getExactClassName`,
and the point cloud built-ins `${POSITION}`, `${COLOR}`, `${NORMAL}`.

**Point clouds** (`pnts` and glTF `POINTS`): per-vertex `COLOR_0` and `NORMAL` (lit), size attenuation from each tile's estimated
point spacing, and eye-dome lighting (`config.pointCloud`). Per-point batch tables are styled too. Point *sizes* need OpenGL:
bgfx cannot set a point size on Direct3D or through its SPIR-V path (Vulkan), where points are one pixel and unrounded.
EDL needs three framebuffer attachments (otherwise points are drawn directly).

**Clipping.** `setClippingPlanes(ClippingPlaneCollection)` takes planes in a local frame (`modelMatrix`, e.g. an ENU frame), with
`unionClippingRegions`, and an `edgeColor` / `edgeWidth` band along the cut; they are converted to relative-to-eye in double
precision every frame (up to 8). `setClippingPolygons(ClippingPolygonCollection)` cuts a vertical column through terrain and
tiles inside the polygons (or only keeps them with `inverse`) using a mask texture drawn in the local tangent plane
(keep polygons under ~100 km across). Standalone entity models are not clipped.

**Imagery layers.** `config.imagery.layers` stacks up to four layers (the legacy `source.overlay*` is the bottom one):
`Ion`, `TileMapService`, `WebMapService`, `WebMapTileService`, `ArcGisMapServer`, `OpenStreetMap` and `UrlTemplate` (XYZ).
Each has `alpha`, `brightness`, `contrast`, `hue`, `saturation`, `gamma`, `show` and `splitDirection` (`Left` / `Right` / `None`),
changeable at run time (`setImageryLayerAppearance`) without reloading tiles. Split layers show on one side of a
divider that the user drags with the mouse (`setImagerySplitPosition`, `imagery.showSplitDivider`).

```cpp
viewer.setStyle(R"({"color": {"conditions": [["${Height} > 100", "color('red')"], ["true", "color('white')"]]}})");
cesium_bgfx::ClippingPlaneCollection cut;
cut.planes = {cesium_bgfx::ClippingPlane::fromPointNormal(pointOnGround, up)};
cut.edgeWidth = 1.0f;
viewer.setClippingPlanes(cut);
```

The test viewer has `--style`, `--imagery-osm`, `--imagery-xyz`, `--imagery-arcgis`, `--imagery-wms`, `--split` and `--clip-height`.

## Spatial analysis, headless rendering, C API, visual tests

* **Spatial analysis** (`SpatialAnalysis.h`): 3D / geodesic / horizontal / vertical distances,
  terrain-clamped polyline length, polygon area (geodesic and 3D), height above terrain,
  line of sight (green visible / red occluded segments), a GPU **viewshed** and terrain
  shading modes (elevation, slope, aspect, contour lines). See
  [docs/SPATIAL_ANALYSIS.md](docs/SPATIAL_ANALYSIS.md).
* **Headless / offscreen**: use `OffscreenWindow` instead of a window (Vulkan, no display
  server) and `GlobeViewer::captureFrame()` for pixels. Backend differences, the sampler slot
  table and the CI recipe are in [docs/BACKENDS.md](docs/BACKENDS.md).
* **C API** (`include/cesium_bgfx/c_api.h`, C99, versioned): for Python / Rust / C# / Qt /
  Flutter. Guide, Qt notes and a tested ctypes binding: [docs/EMBEDDING.md](docs/EMBEDDING.md),
  `examples/python/`.
* **Tests**: `cmake --build build && ctest --test-dir build --output-on-failure`. Tests that
  need a GPU (`visual_*`, `backend_audit`, `c_api`, `python_ctypes`) run headless and are
  *skipped* where no Vulkan device exists. `ctest -L visual` runs the golden-image comparisons;
  refresh them with `CESIUM_BGFX_UPDATE_GOLDEN=1`. `-DCESIUM_BGFX_AUDIT_BACKENDS=ON` also
  compiles every shader for Metal and OpenGL ES.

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

The defaults follow CesiumJS (`ScreenSpaceCameraController`):

| Input | Action |
| --- | --- |
| Left drag, one finger | Spin: grab the globe and turn it under the cursor |
| Right drag, wheel, pinch | Zoom toward the point under the cursor (drag up = in) |
| Middle drag, Ctrl + left or right drag, two fingers dragging together | Tilt around the point under the cursor |
| Twist two fingers | Turn the view around the point between the fingers |
| Shift + left drag | Look around from the camera position |
| Double click, double tap | Fly to the point and move closer (extra) |
| `R` | Fly back to the initial view (extra) |
| `WASD` / arrows, `Q` `E` | Pan, zoom out / in (extra) |
| Left click, tap, `P` | Pick |
| `[` `]` / `-` `=` | Sun azimuth / elevation |
| `Space`, `.` `,`, `\` | Clock: play / pause, faster / slower, reverse |
| `T` | Follow the last picked entity (again to let go) |
| `F` `V` `C`, `0`-`4` | Fullscreen, vsync, disk cache, quality preset |
| `Esc` | Quit |

Drags keep gliding after release (inertia), the camera cannot sink below the
loaded surface (collision detection), and zoom, tilt and look are limited like in
CesiumJS. Touch gestures need a window that forwards finger events
(`InputController::onFingerDown/Move/Up`); the SDL3 window in the tests does, and
switches off SDL's touch-to-mouse emulation. They are bindings like the others:
`InputBinding::touch(TouchGesture::Pinch)` and so on (`Drag`, `Pinch`,
`TwoFingerDrag`, `Twist`, `Tap`, `DoubleTap`).

### Disabling and remapping controls

`config.controls` (`ControlSettings`) maps inputs to actions. Each action has an
`enabled` flag and a list of bindings (`InputBinding`: mouse drag, wheel, key,
click or double click, plus exact `Mod::Shift | Mod::Ctrl | Mod::Alt` modifiers).
It can be changed at any time, from any thread:

```cpp
using namespace cesium_bgfx;

ControlSettings controls = viewer.config().controls;
controls.setEnabled(ControlAction::Look, false);                      // switch one off
controls.bind(ControlAction::Spin, {InputBinding::mouse(MouseButton::Right)});
controls.addBinding(ControlAction::Zoom, InputBinding::wheel(Mod::Ctrl));
controls.bind(ControlAction::ResetView, {InputBinding::key(Key::Home)});
controls.unbind(ControlAction::Quit);
controls.inertiaSpin = 0.0;          // no glide
controls.enableCollisionDetection = false;
viewer.setControls(controls);

viewer.setActionEnabled(ControlAction::Pick, false);   // shorthands
viewer.bindAction(ControlAction::Tilt, {InputBinding::mouse(MouseButton::Middle)});
```

`controls.enabled = false` ignores the keyboard and mouse altogether. `reset()` and
`resetAll()` restore the defaults. The actions are `Spin`, `Zoom`, `Tilt`, `Look`, `Twist`,
`MoveForward/Backward/Left/Right`, `ZoomIn/Out`, `ResetView`, `FlyTo`, `Pick`,
`SunAzimuth/Elevation Decrease/Increase`, `ToggleFullscreen/Vsync/DiskCache`,
`QualityAuto/Low/Medium/High/Ultra` and `Quit`. Drag actions take `Mouse` bindings
(`Zoom` also `Wheel`) or `Touch`; key actions take `Key`; one-shot actions take
`Key`, `MouseClick`, `MouseDoubleClick`, or a `Touch` tap or double tap. A binding of another kind is ignored.

Feel settings: `zoomToCursor`, `invertZoomDrag`, `zoomSensitivity`,
`tiltSensitivity`, `lookSensitivity`, `keyboardSpeed`, `inertiaSpin` and
`inertiaZoom` (0 = none, as in CesiumJS), `enableCollisionDetection`,
`collisionClearance`, `collisionCheckHeight`, `minimumZoomDistance`,
`maximumZoomDistance` and `flyToDuration`.

`InputController` is the class behind this; it can also drive a `GlobeCamera`
on its own, from any windowing system, through its `on*()` event functions
(the `Window` implementation forwards them).

## Known limitations

- Grabbing and zooming toward a pixel use the ellipsoid raised to the surface
  height near the view centre, so on steep terrain the grabbed point can drift
  slightly from the cursor. Collision detection only knows the loaded tiles.
- Depth: on Vulkan, Direct3D and Metal the back buffer is `D32F` with reversed-Z
  (near maps to 1, depth clears to 0, `GEQUAL` test), falling back to `D24S8`
  and the conventional mapping when the GPU lacks it or it would cost MSAA
  samples. On OpenGL the window system owns the depth buffer, so `D24S8` is used.
- Triangle strips and fans, line loops are converted to lists/strips when a tile
  is prepared. Line and point primitives are drawn unlit, one pixel wide (bgfx has
  no point size or line width) and cannot be picked.
- Vector data: draping samples the rendered tiles instead of rasterizing onto
  them (`CesiumVectorOverlays` is not used: the shaders have two overlay
  slots, and sampling also works for 3D Tiles buildings). Draped polygons and
  lines are therefore piecewise linear between samples. Every entity owns its
  own GPU buffers, so tens of thousands of entities are limited by bgfx handle
  counts (`BGFX_CONFIG_MAX_VERTEX_BUFFERS` is 32768). Polygon fills have no
  extrusion; billboard images are read from files or `data:` URIs only (no
  HTTP); models are read synchronously on the render thread and external
  `.bin` / image files next to a `.gltf` are not resolved; KML `Folder`
  visibility is not applied.
- Time-dynamic entities: heights of a sampled position are absolute (the
  height mode is not applied to a moving entity, so it is not draped); CZML
  `INERTIAL` position frames are read as fixed; a `velocityReference` to another
  entity uses the entity's own path; the CZML `clock.step` and time-varying
  styling (colour, width, show over time) are not applied. A moving emitter
  leaves its particles behind assuming it flew straight over their lifetime.
  Particles are not picked, not sorted and use a soft disc rather than an image.
  The leap second table ends at 2017 (TAI-UTC 37 s).
- Each material texture honours its own `texCoord`, but a primitive carries only
  two distinct UV sets for its material textures (a third shares the first slot,
  with a warning). `KHR_texture_transform` is not applied.
- Normal maps on meshes without tangents use screen-space derivative tangent
  frames in the fragment shader (no MikkTSpace tangents are generated).
- Picking tests every triangle of the visible tiles. Feature IDs come from the
  first `EXT_mesh_features` set, as a vertex attribute or a feature ID texture
  (8-bit, nearest sampling, up to four channels).
