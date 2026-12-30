# Cross-backend notes

cesium-bgfx runs on bgfx's Vulkan, Direct3D 11/12, Metal and OpenGL / OpenGL ES
backends. This is what differs between them, how the code adapts, and what is checked
automatically.

## Conventions that differ

| Convention | Vulkan, D3D, Metal | OpenGL, GLES |
|---|---|---|
| Clip-space depth | 0 .. 1 (`homogeneousDepth = false`) | -1 .. 1 (`homogeneousDepth = true`) |
| Texture / frame buffer origin | top-left | bottom-left (`originBottomLeft = true`) |
| Float depth back buffer (reversed-Z) | yes (`D32F`) | no: the window system owns the depth buffer, so `D24S8` and conventional Z |

How each is handled:

* **Projection matrices** are built per backend by `GlobeCamera::getProjectionMatrix(width,
  height, homogeneousDepth, reversedZ)`; the depth test and clear value follow from
  `BgfxContext::depthTestState()` / `clearDepthFor()`.
* **Depth-only passes** (shadow cascades, the viewshed cube, SSAO depth) write
  `d * 2 - 1` when `homogeneousDepth`, as `u_casterParams.x` / `u_vsCasterParams.z` say.
* **Texture origin**: sampling a render target (shadow atlas, viewshed cube, post-processing
  chain) flips `v` when `!originBottomLeft` (`u_shadowAtlas.z`, `u_vsParams.z`, `u_flip`).
* **Headless** (see below) always uses Vulkan: depth 0..1, top-left origin.

`BackendReport` (`BgfxContext::backendReport()`, `GlobeViewer::backendReport()`,
`cb_viewer_get_backend_info()`) reports these flags and the limits. The viewer prints a
warning for each requirement the backend misses.

## Sampler slots

bgfx binds one texture per *stage* across the vertex and fragment shader of a draw: a
second `setTexture(stage, ...)` replaces the first. All backends guarantee 16 slots
(D3D11 16 SRVs, Metal 16, GLES 3.0 16, bgfx `BGFX_CONFIG_MAX_TEXTURE_SAMPLERS`), and the
tile program now uses all of them:

| Slot | Texture | Stage |
|---|---|---|
| 0-3, 6 | base colour, metallic-roughness, normal, emissive, occlusion | fragment |
| 4, 5, 7, 8 | imagery layers 0-3 | fragment |
| 9 | shadow atlas | fragment |
| 10 | night lights | fragment |
| 11 | water mask | fragment |
| 12 | clouds | fragment |
| 13 | viewshed cube | fragment |
| 14 | 3D Tiles style lookup | **vertex** |
| 15 | clipping polygon mask | fragment |

Before Phase 8 the style lookup shared slot 9 with the shadow atlas and the clipping mask
shared slot 10 with the night lights; the later `setTexture` silently won. The static audit
below now guards against that.

## Uniform packing

All uniforms are `vec4` (or arrays of `vec4`) so the layout is identical on every backend
(no `vec3` / `float` packing differences, no `mat3`). The tile fragment shader uses 98 of
the 224 `vec4` GLES 3.0 guarantees; vertex shaders at most 11 of 256.

## What is checked

| Check | Where | Needs |
|---|---|---|
| Sampler slots < 16, no slot shared inside a program, vertex shaders only use `texture2DLod`, uniform budgets | `ctest -R shader_audit` | nothing |
| Every shader compiles for SPIR-V and GLSL 430 | normal build | shaderc |
| Every shader also compiles for **Metal** and **OpenGL ES 3.0** | `-DCESIUM_BGFX_AUDIT_BACKENDS=ON` (output in `build/shaders/audit_*`) | shaderc on any host |
| Every shader compiles for Direct3D (SM 5.0) | normal build on Windows (`dx11` profile; checked with MSVC / Visual Studio 18) | Windows |
| Headless backend conventions and limits | `ctest -R backend_audit` | a Vulkan device |
| Rendered frames on the headless backend | `ctest -L visual` | a Vulkan device |

Direct3D bytecode needs Microsoft's compiler, so it can only be built on Windows; run the
build and `ctest` there (the visual tests need Vulkan, not D3D, so on Windows CI install a
Vulkan driver such as lavapipe, or let the visual tests skip).

## Headless / offscreen rendering

`OffscreenWindow` (a `Window` with no native handle) makes `BgfxContext` run headless:
bgfx creates a Vulkan device without a swap chain and the viewer renders into an offscreen
`BGFX_TEXTURE_RT` target (BGRA8 + D32F). Every "to the screen" view, including the last
post-processing pass, is directed to it (`outputFrameBuffer()`).
`GlobeViewer::captureFrame()`, `ScreenshotSettings` and `cb_viewer_capture_frame()` read it
back with a blit + `bgfx::read`.

* No display server is needed: run it under plain SSH, in containers, or in CI.
* CI needs a Vulkan ICD. On Linux runners without a GPU install Mesa's software driver:
  `apt-get install mesa-vulkan-drivers libvulkan1` (provides `lavapipe`; select it with
  `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json` if a hardware ICD is also
  present). Without any device, `visual_*`, `backend_audit`, `c_api` and `python_ctypes`
  report **skipped**, not failed.
* The offscreen target is not multisampled (`quality.msaaSamples` is ignored) and the
  size follows `OffscreenWindow::resize()`.

The test viewer can use it too: `cesium-bgfx-viewer --offscreen --screenshot out.png [--ion-token ...]`
renders without a window or display (useful over SSH, in VMs without a usable window swap chain, and in CI).

## Visual regression tests

`tests/visual_test.cpp` renders synthetic, fully local content (a generated 3D Tiles tileset
with a textured terrain mesh and three boxes near San Francisco, a generated imagery pyramid,
GeoJSON / CZML) offscreen and compares each frame with `tests/golden/<scenario>.png` by
mean SSIM (luminance, 8x8 windows) and PSNR. Defaults: SSIM >= 0.97 and PSNR >= 24 dB
(`CESIUM_BGFX_SSIM_MIN`, `CESIUM_BGFX_PSNR_MIN`). A failing scenario writes
`build/visual/<scenario>.diff.png` (4x amplified difference).

| Scenario | Covers |
|---|---|
| `tiles_overlay_reversedz` | 3D Tiles, raster overlay (XYZ from `file://`), reversed-Z on Vulkan |
| `pbr_shadows_atmosphere` | PBR materials, cascaded shadow maps, physical atmosphere, HDR post-processing |
| `vectors_labels` | GeoJSON + CZML entities draped on tiles, billboards, labels, polylines |
| `scene_columbus`, `scene_2d` | Columbus view and 2D map |
| `terrain_analysis` | slope shading + contour lines |
| `viewshed` | observer viewshed (depth cube) |

Goldens were produced on Mesa Anv (Intel) with Vulkan; Direct3D 11 on WARP (Windows software rendering) matches them within these thresholds, label text shifting by about a pixel; the thresholds absorb small driver
differences (rasteriser rounding, texture filtering). To refresh them after an intentional
change: `CESIUM_BGFX_UPDATE_GOLDEN=1 ctest -L visual` (or run
`visual-test <scenario> <work> <golden-dir> <data-dir> --update`), then review the images.
Sun, camera, clock and quality are fixed in the scenarios; clouds and ocean (which animate
with wall time) are off.

## HLSL pitfalls found by running on Direct3D

* A global `const float X = ...;` is **not** a compile-time constant in HLSL: without `static` it becomes a
  constant-buffer entry that nobody uploads, so it reads 0 (`PI` was 0 in `fs_tile.sc`: infinite diffuse
  lighting, white or black tiles on Direct3D, fine on Vulkan). Use `#define`. `ctest -R shader_audit`
  rejects top-level `const` declarations.
