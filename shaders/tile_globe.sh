#ifndef TILE_GLOBE_SH
#define TILE_GLOBE_SH

// The position of a tile vertex on the 3D globe, relative to the eye and with
// terrain exaggeration, as vs_tile.sc computes it. Used by the depth-only passes
// (shadow maps, SSAO depth), which only draw the globe.
#include "scene_mode.sh"

uniform vec4 u_mapOffset; // w: rigid model (> 0.5)

vec3 tileGlobePosition(vec3 position, vec3 mapStream, vec4 normalStream)
{
    bool rigid = u_mapOffset.w > 0.5;
    vec3 globe = mul(u_model[0], vec4(position, 1.0)).xyz;
    if (!rigid)
    {
        vec3 up = normalize(normalStream.xyz * 2.0 - 1.0);
        globe += up * ((u_sceneParams0.z - 1.0) * (mapStream.z - u_sceneParams0.w));
    }
    return globe;
}

#endif
