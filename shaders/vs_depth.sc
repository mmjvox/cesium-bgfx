$input a_position, a_texcoord5, a_texcoord6
$output v_texcoord0

// Depth pre-pass for SSAO: writes the eye depth (metres along the view axis).
#include <bgfx_shader.sh>
#include "tile_globe.sh"

void main()
{
    vec3 p = tileGlobePosition(a_position, a_texcoord5.xyz, a_texcoord6);
    vec4 clip = mul(u_viewProj, vec4(p, 1.0));
    gl_Position = clip;
    v_texcoord0 = vec2(clip.w, 0.0);
}
