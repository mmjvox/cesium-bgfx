$input a_position, a_normal, a_tangent, a_texcoord0, a_texcoord1, a_texcoord2, a_color0, a_texcoord3
$output v_worldPos, v_normal, v_tangent, v_texcoord0, v_overlayUv, v_color0, v_uvSet1

#include <bgfx_shader.sh>

void main()
{
    vec4 worldPos = mul(u_model[0], vec4(a_position, 1.0));
    v_worldPos    = worldPos.xyz;
    gl_Position   = mul(u_viewProj, worldPos);

    v_normal    = normalize(mul(u_model[0], vec4(a_normal, 0.0)).xyz);
    v_tangent   = vec4(normalize(mul(u_model[0], vec4(a_tangent.xyz, 0.0)).xyz), a_tangent.w);
    v_texcoord0 = a_texcoord0;
    v_overlayUv = vec4(a_texcoord1, a_texcoord2);
    v_color0    = a_color0;
    v_uvSet1    = a_texcoord3;
}
