$input a_position, a_normal, a_color0, a_texcoord5, a_texcoord6, a_texcoord7
$output v_worldPos, v_normal, v_color0, v_styleColor, v_pointExtra

// Point clouds: scene-mode aware placement as in vs_tile, 3D Tiles style
// (colour / show / pointSize per feature), and point size with attenuation.
#define BGFX_CONFIG_MAX_BONES 2
#include <bgfx_shader.sh>
#include "scene_mode.sh"
#include "style.sh"

uniform vec4 u_mapOffset;     // xy: primitive origin on the map minus the camera's (m)
uniform vec4 u_pointParams0;  // x base size (px), y attenuation (> 0.5), z attenuation scale, w maximum size (px)
uniform vec4 u_pointParams1;  // x minimum size (px), y pixels per metre at unit depth, z lit (> 0.5), w unused
uniform vec4 u_pointSpacing;  // x typical distance between neighbouring points of this primitive (m)

void main()
{
    vec3 globe = mul(u_model[0], vec4(a_position, 1.0)).xyz;
    vec3 up    = normalize(a_texcoord6.xyz * 2.0 - 1.0);
    float height = a_texcoord5.z;
    globe += up * ((u_sceneParams0.z - 1.0) * (height - u_sceneParams0.w));

    vec3 map      = mapRelativeToEye(a_texcoord5.xy + u_mapOffset.xy, height);
    vec3 worldPos = blendScenePosition(globe, map);
    gl_Position   = mul(u_viewProj, vec4(worldPos, 1.0));

    float stylePointSize;
    fetchStyle(a_texcoord7, v_styleColor, stylePointSize);

    // Size in pixels. With attenuation the point grows as the cloud comes closer, so
    // that neighbouring points keep touching; the style's pointSize scales it.
    float size = stylePointSize > 0.0 ? stylePointSize : u_pointParams0.x;
    if (u_pointParams0.y > 0.5)
    {
        float depth   = max(gl_Position.w, 1e-3);
        float spacing = u_pointSpacing.x * u_pointParams1.y / depth; // pixels between neighbours
        float scale   = stylePointSize > 0.0 ? stylePointSize / max(u_pointParams0.x, 1e-3) : 1.0;
        size = clamp(spacing * u_pointParams0.z, u_pointParams1.x, u_pointParams0.w) * scale;
    }
#if BGFX_SHADER_LANGUAGE_GLSL
    gl_PointSize = max(size, 1.0);
#endif

    v_worldPos   = globe;
    v_normal     = normalize(mul(u_model[0], vec4(a_normal, 0.0)).xyz);
    v_color0     = a_color0;
    v_pointExtra = vec4(gl_Position.w, 0.0, 0.0, 0.0);
}
