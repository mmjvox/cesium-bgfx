$input v_normal, v_texcoord0, v_color0

#include <bgfx_shader.sh>

SAMPLER2D(s_texColor, 0);
uniform vec4 u_baseColorFactor;
uniform vec4 u_lightDir; // xyz = normalized view-space light direction, w = ambient intensity

void main()
{
    vec4 texColor  = texture2D(s_texColor, v_texcoord0);
    vec4 baseColor = texColor * u_baseColorFactor * v_color0;

    vec3 N = normalize(v_normal);
    vec3 L = normalize(u_lightDir.xyz);
    float ndotl   = max(dot(N, L), 0.0);
    float ambient = u_lightDir.w;
    float light   = ambient + (1.0 - ambient) * ndotl;

    gl_FragColor = vec4(baseColor.rgb * light, baseColor.a);
}
