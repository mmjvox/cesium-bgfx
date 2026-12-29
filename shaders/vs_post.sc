$input a_position
$output v_texcoord0

// Full-screen triangle of the post-processing passes. v_texcoord0 is the
// texture coordinate of the previous pass's target.
#include <bgfx_shader.sh>

uniform vec4 u_ppFlipV; // x: 1 when texture coordinates start at the top (Direct3D, Metal, Vulkan)

void main()
{
    gl_Position = vec4(a_position.xy, 0.0, 1.0);
    vec2 uv = a_position.xy * 0.5 + 0.5;
    v_texcoord0 = vec2(uv.x, u_ppFlipV.x > 0.5 ? 1.0 - uv.y : uv.y);
}
