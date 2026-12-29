$input v_color0, v_texcoord0

#include <bgfx_shader.sh>
#include "hdr.sh"

uniform vec4 u_partSize; // z = softness

void main()
{
    float r = length(v_texcoord0);
    if (r > 1.0)
    {
        discard;
    }
    float soft = clamp(u_partSize.z, 0.0, 1.0);
    float edge = 1.0 - smoothstep(1.0 - soft, 1.0, r);
    gl_FragColor = vec4(uiColor(v_color0.rgb), v_color0.a * edge);
}
