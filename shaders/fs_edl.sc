$input v_texcoord0

// Eye-dome lighting composite. Reads the point cloud's colour and eye depth,
// darkens points that have nearer neighbours (the depth contrast makes silhouettes
// and shapes readable), and writes the result with the points' own depth so the
// globe and the models in front of them still hide them.
#include <bgfx_shader.sh>
#include "hdr.sh"

SAMPLER2D(s_edlColor, 0);
SAMPLER2D(s_edlDepth, 1);

uniform vec4 u_edlParams;  // x strength, y radius (px), z texel width, w texel height
uniform vec4 u_edlParams2; // x 1 if the clip-space depth range is [-1, 1] (OpenGL), y: see vs_screen

void main()
{
    vec2 uv = v_texcoord0;
    float depth = texture2D(s_edlDepth, uv).r;
    if (depth <= 0.0)
    {
        discard;
    }

    float logDepth = log2(depth);
    vec2 texel = u_edlParams.zw * u_edlParams.y;
    float response = 0.0;
    vec2 offsets[4];
    offsets[0] = vec2(1.0, 0.0);
    offsets[1] = vec2(-1.0, 0.0);
    offsets[2] = vec2(0.0, 1.0);
    offsets[3] = vec2(0.0, -1.0);
    for (int i = 0; i < 4; ++i)
    {
        float neighbour = texture2D(s_edlDepth, uv + offsets[i] * texel).r;
        // Background neighbours do not darken; only nearer points do.
        if (neighbour > 0.0)
        {
            response += max(0.0, logDepth - log2(neighbour));
        }
    }
    float shade = exp(-(response * 0.25) * 300.0 * u_edlParams.x);

    vec4 color = texture2D(s_edlColor, uv);

    // The window-space depth of the point, from the projection of this view.
    vec4 clip = mul(u_proj, vec4(0.0, 0.0, -depth, 1.0));
    float z = clip.z / clip.w;
    gl_FragDepth = u_edlParams2.x > 0.5 ? z * 0.5 + 0.5 : z;
    gl_FragColor = vec4(uiColor(color.rgb * shade), 1.0);
}
