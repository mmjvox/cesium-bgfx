// Shared by the vertex shaders: placing a vertex in the 3D globe, on the flat
// map, or in between (scene modes 3D / 2D / Columbus view and the morph).
//
//   u_sceneParams0  x globe blend (0 = 3D globe, 1 = flat map)
//                   y height scale (1 = relief, 0 = flat: 2D)
//                   z terrain exaggeration
//                   w exaggeration reference height (m)
//   u_mapEye        xy unused, z height of the camera on the map (m)
//
// All positions are relative to the eye ("RTE"); the eye of the globe and of the
// map are different points, and the morph blends the *relative* positions, which
// is the same as blending the two cameras.
#ifndef SCENE_MODE_SH
#define SCENE_MODE_SH

uniform vec4 u_sceneParams0;
uniform vec4 u_mapEye;

// A height scaled about the reference height by the terrain exaggeration.
float exaggeratedHeight(float height)
{
    return u_sceneParams0.w + (height - u_sceneParams0.w) * u_sceneParams0.z;
}

// Flat-map position relative to the eye, in the renderer's axes (map x, y, z
// become world Y, Z, X): `mapXY` is the map position minus the eye's, `height`
// the height above the ellipsoid.
vec3 mapRelativeToEye(vec2 mapXY, float height)
{
    return vec3(exaggeratedHeight(height) * u_sceneParams0.y - u_mapEye.z, mapXY.x, mapXY.y);
}

// Where a vertex ends up: `globe` is its position on the globe and `map` on
// the map (both relative to their eye).
vec3 blendScenePosition(vec3 globe, vec3 map)
{
    return u_sceneParams0.x < 0.0001 ? globe : mix(globe, map, u_sceneParams0.x);
}

#endif
