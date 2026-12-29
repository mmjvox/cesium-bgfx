$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// Night vision. u_ppUser[0]: x gain (default 3), y noise amount, z vignette
void main()
{
    vec2 uv = v_texcoord0;
    vec3 c = texture2D(s_ppColor, uv).rgb;
    float luma = ppLuma(c);
    float gain = max(u_ppUser[0].x, 0.1);
    float grain = fract(sin(dot(uv * u_ppTime.yz + u_ppTime.x, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;
    luma = clamp(pow(luma, 0.6) * gain * 0.5 + grain * u_ppUser[0].y, 0.0, 1.0);
    vec2 d = uv - 0.5;
    float vignette = 1.0 - smoothstep(0.3, 0.75, length(d)) * u_ppUser[0].z;
    float scan = 0.94 + 0.06 * sin(uv.y * u_ppTime.z * 1.5);
    gl_FragColor = vec4(vec3(0.1, 1.0, 0.2) * luma * vignette * scan, 1.0);
}
