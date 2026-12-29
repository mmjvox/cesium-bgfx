$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// Thermal / infrared look: luminance mapped onto a heat palette.
// u_ppUser[0]: x contrast (default 1.4)
void main()
{
    vec3 c = texture2D(s_ppColor, v_texcoord0).rgb;
    float h = clamp(pow(ppLuma(c), 0.8) * max(u_ppUser[0].x, 0.1), 0.0, 1.0);
    vec3 cold = vec3(0.0, 0.0, 0.35);
    vec3 mid1 = vec3(0.6, 0.0, 0.6);
    vec3 mid2 = vec3(1.0, 0.45, 0.0);
    vec3 hot  = vec3(1.0, 1.0, 0.85);
    vec3 col = h < 0.33 ? mix(cold, mid1, h / 0.33) : (h < 0.66 ? mix(mid1, mid2, (h - 0.33) / 0.33) : mix(mid2, hot, (h - 0.66) / 0.34));
    gl_FragColor = vec4(col, 1.0);
}
