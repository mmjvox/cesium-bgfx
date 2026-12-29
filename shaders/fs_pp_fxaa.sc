$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// FXAA (after Timothy Lottes' FXAA 2 / 3 "console" variant) on display colour.
void main()
{
    vec2 uv = v_texcoord0;
    vec2 t = u_ppTexel.xy;
    vec3 rgbNW = texture2D(s_ppColor, uv + vec2(-1.0, -1.0) * t).rgb;
    vec3 rgbNE = texture2D(s_ppColor, uv + vec2( 1.0, -1.0) * t).rgb;
    vec3 rgbSW = texture2D(s_ppColor, uv + vec2(-1.0,  1.0) * t).rgb;
    vec3 rgbSE = texture2D(s_ppColor, uv + vec2( 1.0,  1.0) * t).rgb;
    vec3 rgbM  = texture2D(s_ppColor, uv).rgb;
    float lNW = ppLuma(rgbNW);
    float lNE = ppLuma(rgbNE);
    float lSW = ppLuma(rgbSW);
    float lSE = ppLuma(rgbSE);
    float lM  = ppLuma(rgbM);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125))
    {
        gl_FragColor = vec4(rgbM, 1.0);
        return;
    }
    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float dirReduce = max((lNW + lNE + lSW + lSE) * 0.25 * (1.0 / 8.0), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2_splat(-8.0), vec2_splat(8.0)) * t;
    vec3 rgbA = 0.5 * (texture2D(s_ppColor, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                       texture2D(s_ppColor, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (texture2D(s_ppColor, uv + dir * -0.5).rgb +
                                     texture2D(s_ppColor, uv + dir * 0.5).rgb);
    float lB = ppLuma(rgbB);
    gl_FragColor = vec4((lB < lMin || lB > lMax) ? rgbA : rgbB, 1.0);
}
