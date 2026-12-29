$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// 9-tap tent upsample, added onto the larger level (additive blending).
void main()
{
    vec2 uv = v_texcoord0;
    vec2 t = u_ppTexel.xy;
    vec3 s = texture2D(s_ppColor, uv + t * vec2(-1.0, -1.0)).rgb;
    s += texture2D(s_ppColor, uv + t * vec2( 0.0, -1.0)).rgb * 2.0;
    s += texture2D(s_ppColor, uv + t * vec2( 1.0, -1.0)).rgb;
    s += texture2D(s_ppColor, uv + t * vec2(-1.0,  0.0)).rgb * 2.0;
    s += texture2D(s_ppColor, uv).rgb * 4.0;
    s += texture2D(s_ppColor, uv + t * vec2( 1.0,  0.0)).rgb * 2.0;
    s += texture2D(s_ppColor, uv + t * vec2(-1.0,  1.0)).rgb;
    s += texture2D(s_ppColor, uv + t * vec2( 0.0,  1.0)).rgb * 2.0;
    s += texture2D(s_ppColor, uv + t * vec2( 1.0,  1.0)).rgb;
    gl_FragColor = vec4(s / 16.0 * u_ppA.x, 1.0);
}
