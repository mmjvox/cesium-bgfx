$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

void main()
{
    // u_ppA: x threshold, y soft knee
    vec3 c = min(texture2D(s_ppColor, v_texcoord0).rgb, vec3_splat(64.0));
    float br = max(c.r, max(c.g, c.b));
    float knee = max(u_ppA.y, 1e-4);
    float soft = clamp(br - u_ppA.x + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-4);
    float contribution = max(soft, br - u_ppA.x) / max(br, 1e-4);
    gl_FragColor = vec4(c * max(contribution, 0.0), 1.0);
}
