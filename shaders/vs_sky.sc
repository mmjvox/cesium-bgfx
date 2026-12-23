$input a_position
$output v_texcoord0

#include <bgfx_shader.sh>

void main()
{
    gl_Position = vec4(a_position.xy, 0.9999, 1.0);
    // NDC [-1, 1] -> UV [0, 1]
    v_texcoord0 = a_position.xy * 0.5 + 0.5;
}
