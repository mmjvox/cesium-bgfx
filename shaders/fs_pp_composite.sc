$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"
#include "tonemap.sh"

// Scene (s_ppColor, linear HDR) x occlusion (s_ppAux) + bloom (s_ppAux2),
// exposure, tone mapping and gamma.
//   u_ppA: x exposure, y gamma, z bloom intensity, w occlusion strength
//   u_ppB: x tone mapper id, y has occlusion, z has bloom
void main()
{
    vec2 uv = v_texcoord0;
    vec3 c = min(texture2D(s_ppColor, uv).rgb, vec3_splat(1000.0));
    if (u_ppB.y > 0.5)
    {
        float ao = texture2D(s_ppAux, uv).x;
        c *= mix(1.0, ao, u_ppA.w);
    }
    if (u_ppB.z > 0.5)
    {
        c += texture2D(s_ppAux2, uv).rgb * u_ppA.z;
    }
    c *= u_ppA.x;
    gl_FragColor = vec4(toneMapToDisplay(c, u_ppB.x, u_ppA.y), 1.0);
}
