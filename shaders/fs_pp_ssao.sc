$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// Screen-space ambient occlusion from the eye-depth buffer (s_ppAux).
//   u_ppA: x tan(fovY / 2) * aspect, y tan(fovY / 2), z radius (m), w bias (m)
//   u_ppB: x intensity, y sample count, z maximum distance (m)

float eyeDepth(vec2 uv)
{
    return texture2DLod(s_ppAux, uv, 0.0).x;
}

vec3 viewPosition(vec2 uv, float depth)
{
    vec2 ndc = uv * 2.0 - 1.0;
    if (u_ppFlipV.x > 0.5)
    {
        ndc.y = -ndc.y;
    }
    return vec3(ndc.x * u_ppA.x * depth, ndc.y * u_ppA.y * depth, depth);
}

vec2 uvFromView(vec3 p)
{
    vec2 ndc = vec2(p.x / (p.z * u_ppA.x), p.y / (p.z * u_ppA.y));
    if (u_ppFlipV.x > 0.5)
    {
        ndc.y = -ndc.y;
    }
    return ndc * 0.5 + 0.5;
}

void main()
{
    vec2 uv = v_texcoord0;
    float depth = eyeDepth(uv);
    if (depth <= 0.0 || depth > u_ppB.z)
    {
        gl_FragColor = vec4_splat(1.0);
        return;
    }
    vec2 t = u_ppTexel.xy;
    vec3 P = viewPosition(uv, depth);

    // Normal from the smaller depth difference on each axis.
    float dR = eyeDepth(uv + vec2(t.x, 0.0));
    float dL = eyeDepth(uv - vec2(t.x, 0.0));
    float dU = eyeDepth(uv + vec2(0.0, t.y));
    float dD = eyeDepth(uv - vec2(0.0, t.y));
    vec3 dx = abs(dR - depth) < abs(depth - dL) ? viewPosition(uv + vec2(t.x, 0.0), dR) - P : P - viewPosition(uv - vec2(t.x, 0.0), dL);
    vec3 dy = abs(dU - depth) < abs(depth - dD) ? viewPosition(uv + vec2(0.0, t.y), dU) - P : P - viewPosition(uv - vec2(0.0, t.y), dD);
    if (dR <= 0.0 || dL <= 0.0 || dU <= 0.0 || dD <= 0.0)
    {
        gl_FragColor = vec4_splat(1.0); // a silhouette against the sky
        return;
    }
    vec3 N = normalize(cross(dx, dy));
    if (N.z > 0.0)
    {
        N = -N;
    }

    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 helper = abs(N.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(helper, N));
    vec3 B = cross(N, T);

    float radius = u_ppA.z;
    float count = clamp(u_ppB.y, 4.0, 32.0);
    float occlusion = 0.0;
    for (int i = 0; i < 32; ++i)
    {
        if (float(i) >= count)
        {
            break;
        }
        float u = (float(i) + 0.5) / count;
        float phi = float(i) * 2.399963 + noise * 6.2831853;
        float ring = sqrt(1.0 - u * u);
        vec3 dir = T * (cos(phi) * ring) + B * (sin(phi) * ring) + N * u;
        float len = radius * mix(0.1, 1.0, u * u);
        vec3 S = P + dir * len;
        if (S.z <= 0.01)
        {
            continue;
        }
        vec2 suv = uvFromView(S);
        float sd = eyeDepth(suv);
        if (sd > 0.0 && sd < S.z - u_ppA.w)
        {
            occlusion += smoothstep(0.0, 1.0, radius / abs(depth - sd));
        }
    }
    float ao = 1.0 - clamp(occlusion / count * u_ppB.x, 0.0, 1.0);
    gl_FragColor = vec4_splat(ao);
}
