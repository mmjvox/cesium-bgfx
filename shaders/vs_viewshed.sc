$input a_position, a_texcoord5, a_texcoord6
$output v_texcoord0

// Depth-only pass of one face of the viewshed cube: the globe geometry as seen
// from the observer. Writes the distance to the observer (see ViewshedRenderer).
#include <bgfx_shader.sh>
#include "tile_globe.sh"

uniform vec4 u_vsCasterRows[3]; // right, up and forward axes of the face (w: -dot(axis, observer))
uniform vec4 u_vsCasterParams;  // x near, y far, z 1 if the clip depth range is [-1, 1] (OpenGL), w max distance

void main()
{
    vec3 p = tileGlobePosition(a_position, a_texcoord5.xyz, a_texcoord6);
    float x = dot(u_vsCasterRows[0].xyz, p) + u_vsCasterRows[0].w;
    float y = dot(u_vsCasterRows[1].xyz, p) + u_vsCasterRows[1].w;
    float w = dot(u_vsCasterRows[2].xyz, p) + u_vsCasterRows[2].w;
    float n = u_vsCasterParams.x;
    float f = u_vsCasterParams.y;
    float z = f / (f - n) * (w - n);
    if (u_vsCasterParams.z > 0.5)
    {
        z = z * 2.0 - w;
    }
    gl_Position = vec4(x, y, z, w);
    vec3 d = vec3(x, y, w);
    // x, y and w are the components along the (orthonormal) face axes: the length is the distance.
    v_texcoord0 = vec2(length(d) / u_vsCasterParams.w, 0.0);
}
