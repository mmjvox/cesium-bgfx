$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// Depth-aware 5x5 blur of the occlusion (s_ppColor); depth is in s_ppAux.
void main()
{
    vec2 uv = v_texcoord0;
    float centre = texture2DLod(s_ppAux, uv, 0.0).x;
    float sum = 0.0;
    float weight = 0.0;
    for (int j = -2; j <= 2; ++j)
    {
        for (int i = -2; i <= 2; ++i)
        {
            vec2 o = uv + vec2(float(i), float(j)) * u_ppTexel.xy;
            float d = texture2DLod(s_ppAux, o, 0.0).x;
            float w = 1.0 / (1.0 + 20.0 * abs(d - centre) / max(centre, 1.0));
            sum += texture2DLod(s_ppColor, o, 0.0).x * w;
            weight += w;
        }
    }
    gl_FragColor = vec4_splat(sum / max(weight, 1e-4));
}
