$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// 13-tap downsample (Jimenez, "Next generation post processing in Call of Duty").
void main()
{
    vec2 uv = v_texcoord0;
    vec2 t = u_ppTexel.xy;
    vec3 a = texture2D(s_ppColor, uv + t * vec2(-2.0, -2.0)).rgb;
    vec3 b = texture2D(s_ppColor, uv + t * vec2( 0.0, -2.0)).rgb;
    vec3 c = texture2D(s_ppColor, uv + t * vec2( 2.0, -2.0)).rgb;
    vec3 d = texture2D(s_ppColor, uv + t * vec2(-2.0,  0.0)).rgb;
    vec3 e = texture2D(s_ppColor, uv).rgb;
    vec3 f = texture2D(s_ppColor, uv + t * vec2( 2.0,  0.0)).rgb;
    vec3 g = texture2D(s_ppColor, uv + t * vec2(-2.0,  2.0)).rgb;
    vec3 h = texture2D(s_ppColor, uv + t * vec2( 0.0,  2.0)).rgb;
    vec3 i = texture2D(s_ppColor, uv + t * vec2( 2.0,  2.0)).rgb;
    vec3 j = texture2D(s_ppColor, uv + t * vec2(-1.0, -1.0)).rgb;
    vec3 k = texture2D(s_ppColor, uv + t * vec2( 1.0, -1.0)).rgb;
    vec3 l = texture2D(s_ppColor, uv + t * vec2(-1.0,  1.0)).rgb;
    vec3 m = texture2D(s_ppColor, uv + t * vec2( 1.0,  1.0)).rgb;
    vec3 result = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
    gl_FragColor = vec4(result, 1.0);
}
