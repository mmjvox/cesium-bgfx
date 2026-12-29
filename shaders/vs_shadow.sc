$input a_position, a_texcoord5, a_texcoord6
$output v_texcoord0

// Depth-only pass of one shadow cascade: the globe geometry as seen by the Sun.
// The light matrix is three rows (x, y and depth in 0..1, see ShadowRenderer).
#include <bgfx_shader.sh>
#include "tile_globe.sh"

uniform vec4 u_casterRows[3];
uniform vec4 u_casterParams; // x: 1 if the clip depth range is [-1, 1] (OpenGL)

void main()
{
    vec3 p = tileGlobePosition(a_position, a_texcoord5.xyz, a_texcoord6);
    float x = dot(u_casterRows[0].xyz, p) + u_casterRows[0].w;
    float y = dot(u_casterRows[1].xyz, p) + u_casterRows[1].w;
    float d = dot(u_casterRows[2].xyz, p) + u_casterRows[2].w;
    gl_Position = vec4(x, y, u_casterParams.x > 0.5 ? d * 2.0 - 1.0 : d, 1.0);
    v_texcoord0 = vec2(d, 0.0);
}
