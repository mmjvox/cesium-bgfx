# Spatial analysis

All of it lives in `include/cesium_bgfx/SpatialAnalysis.h` and is reachable through
`GlobeViewer` and the C API.

## Measurements (`SpatialAnalysis`)

| Function | Result |
|---|---|
| `measureDistance(a, b)` | straight 3D distance, horizontal and vertical components (on the local horizontal plane at the lower point), geodesic surface distance (Vincenty) |
| `geodesicDistance(lon1, lat1, lon2, lat2)` | WGS84 geodesic, falls back to a spherical estimate for nearly antipodal points |
| `polylineDistanceClamped(path, step)` | the path is densified to `step` metres, every point is set onto the loaded surface, 3D segments are summed |
| `polygonAreaGeodesic(ring)` | area on the ellipsoid via the authalic sphere (spherical-excess fan); ~0.1 % for edges up to a few hundred km |
| `polygonArea3D(rings, sampler)` | sum of triangle areas in ECEF; with a surface sampler the polygon is subdivided and draped (terrain area); holes supported |
| `heightAboveTerrain(p)`, `surfaceHeight(lon, lat)` | vertical ray against the rendered tiles; nothing where none are loaded |

The surface-bound functions use the tiles drawn last frame (`GlobeViewer::analysis()`,
render thread). Accuracy of those results follows the tile LOD currently loaded.

## Line of sight

`GlobeViewer::addLineOfSight(observer, target, id)` casts a double-sided ray against the
rendered tiles (terrain and buildings alike) and adds entities `<id>/visible` (green, from
the observer to the first obstruction) and `<id>/occluded` (red, from there to the target);
if nothing blocks the segment it is one green polyline. `SpatialAnalysis::lineOfSight`
returns the numbers only (`LineOfSightResult`).

## Viewshed (GPU)

`GlobeViewer::setViewshed({.enabled = true, .observer = ..., .maxDistanceMeters = ...})`.
Every frame the visible tiles are drawn six times (cube faces) from the observer into one
`R32F` target holding the distance to the observer (`vs_viewshed.sc`, `AnalysisRenderer`).
The tile fragment shader (`analysis.sh`, sampler slot 13) projects each surface point into
that cube and compares distances: **green = visible, red = occluded**, nothing beyond
`maxDistanceMeters` or outside the optional horizontal / vertical field of view. The bias is
constant + proportional to distance + scaled by the grazing angle, so flat terrain seen from a
low observer does not speckle; surfaces facing away from the observer are occluded. Works on
terrain and 3D Tiles buildings. 3D scene mode only; cost is six extra passes over the visible
geometry, so lower `resolution` (default 1024 per face) on weak GPUs.
Entities (vector data) are not part of the occluder set.

## Terrain shading (`TerrainAnalysisSettings`, `fs_tile.sc` via `analysis.sh`)

* `Elevation`: colour ramp by height above the ellipsoid (computed from the camera-relative
  position with a sphere of the local radius of curvature: centimetres near the camera, a few
  decimetres at 20 km; use it for local analysis).
* `Slope`: ramp by the angle between the screen-space-derivative face normal and the local up.
* `Aspect`: hue wheel by the compass direction a slope faces; flat areas stay grey.
* Contours: lines every `contourIntervalMeters` of height, with every `contourIndexEvery`-th line
  drawn double width; line width is in screen pixels (derivative based), also usable without a
  colour mode.

Ramps take up to 8 stops (value in metres or degrees, sRGB colour); an empty ramp uses a default.
The modes apply to every drawn tile, including unlit (photogrammetry) content.
