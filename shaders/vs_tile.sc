$input a_position, a_normal, a_tangent, a_texcoord0, a_texcoord1, a_texcoord2, a_color0, a_texcoord3, a_texcoord4, a_texcoord5, a_texcoord6, a_texcoord7
$output v_worldPos, v_normal, v_tangent, v_texcoord0, v_overlayUv, v_overlayUv2, v_color0, v_uvSet1, v_styleColor

// u_model[1]: the model matrix for the flat map (rigid models).
#define BGFX_CONFIG_MAX_BONES 2
#include <bgfx_shader.sh>
#include "scene_mode.sh"
#include "style.sh"

// Second vertex stream (see TileMapVertex): a_texcoord5 = map x, y relative to
// the primitive's origin and the height; a_texcoord6 = geodetic surface normal.
uniform vec4 u_mapOffset; // xy: primitive origin on the map minus the camera's (m); w: rigid model (> 0.5)

void main()
{
    // Globe position (relative to the eye), exaggerated along the surface normal.
    // A standalone model is rigid: it is moved as a whole (u_model[0] on the
    // globe, u_model[1] on the map), not exaggerated vertex by vertex.
    bool rigid = u_mapOffset.w > 0.5;
    vec3 globe = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    vec3 up    = normalize(a_texcoord6.xyz * 2.0 - 1.0);
    float height = a_texcoord5.z;
    if (!rigid)
    {
        globe += up * ((u_sceneParams0.z - 1.0) * (height - u_sceneParams0.w));
    }

    vec3 map = mapRelativeToEye(a_texcoord5.xy + u_mapOffset.xy, height);
    if (rigid)
    {
        map = mul(u_model[1], vec4(a_position, 1.0)).xyz;
    }

    vec3 worldPos = blendScenePosition(globe, map);
    v_worldPos    = globe;
    gl_Position   = mul(u_viewProj, vec4(worldPos, 1.0));

    v_normal    = normalize(mul(u_model[0], vec4(a_normal, 0.0)).xyz);
    v_tangent   = vec4(normalize(mul(u_model[0], vec4(a_tangent.xyz, 0.0)).xyz), a_tangent.w);
    v_texcoord0 = a_texcoord0;
    v_overlayUv = vec4(a_texcoord1, a_texcoord2);
    v_color0    = a_color0;
    v_uvSet1    = a_texcoord3;
    v_overlayUv2 = a_texcoord4;

    float stylePointSize;
    fetchStyle(a_texcoord7, v_styleColor, stylePointSize);
}
