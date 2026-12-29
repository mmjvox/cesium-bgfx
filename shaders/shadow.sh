#ifndef SHADOW_SH
#define SHADOW_SH

// Receiving cascaded shadow maps (see ShadowRenderer.cpp). The cascades are
// side by side in one R32F atlas holding each texel's depth along the Sun's rays.

SAMPLER2D(s_shadowMap, 9);

uniform vec4 u_shadowParams;  // x on (> 0.5), y soft (> 0.5), z bias (texels), w normal bias (texels)
uniform vec4 u_shadowAtlas;   // x cascade count, y blend fraction, z 1 if v is flipped (origin top), w 1 / cascade resolution
uniform vec4 u_shadowSun;     // xyz direction to the Sun (ECEF)
uniform vec4 u_shadowForward; // xyz camera forward, w shadow strength
uniform vec4 u_shadowSplits;  // far distance (m along the view direction) of each cascade
uniform vec4 u_shadowInfo[4]; // x texel size (m), y 1 / depth range (1 / m)
uniform vec4 u_shadowRows[12]; // per cascade: x, y and depth rows of the light matrix

float shadowTap(float cascade, vec2 st, float depthRef)
{
    st = clamp(st, vec2_splat(0.0), vec2_splat(1.0));
    float v = u_shadowAtlas.z > 0.5 ? 1.0 - st.y : st.y;
    float stored = texture2DLod(s_shadowMap, vec2((cascade + st.x) / u_shadowAtlas.x, v), 0.0).x;
    return depthRef <= stored ? 1.0 : 0.0;
}

// 1 = lit, 0 = shadowed, in one cascade.
float shadowInCascade(int c, vec3 pos, vec3 N, float cosL, vec2 fragCoord)
{
    vec4 info = u_shadowInfo[c];
    float texel = info.x;
    vec3 p = pos + N * (u_shadowParams.w * texel);
    vec4 rowX = u_shadowRows[c * 3];
    vec4 rowY = u_shadowRows[c * 3 + 1];
    vec4 rowZ = u_shadowRows[c * 3 + 2];
    vec2 st = vec2(dot(rowX.xyz, p) + rowX.w, dot(rowY.xyz, p) + rowY.w) * 0.5 + 0.5;
    float depth = dot(rowZ.xyz, p) + rowZ.w;
    float slope = clamp(sqrt(max(1.0 - cosL * cosL, 0.0)) / max(cosL, 0.05), 0.0, 6.0);
    float ref = depth - u_shadowParams.z * texel * (1.0 + slope) * info.y;
    if (st.x < 0.0 || st.x > 1.0 || st.y < 0.0 || st.y > 1.0)
    {
        return 1.0;
    }

    float fc = float(c);
    float texelUv = u_shadowAtlas.w;
    if (u_shadowParams.y > 0.5)
    {
        // Soft: 3x3 taps on a disc rotated per pixel (interleaved gradient noise).
        float noise = fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
        float angle = noise * 6.2831853;
        vec2 ax = vec2(cos(angle), sin(angle)) * texelUv * 1.25;
        vec2 ay = vec2(-ax.y, ax.x);
        float sum = 0.0;
        for (int j = -1; j <= 1; ++j)
        {
            for (int i = -1; i <= 1; ++i)
            {
                sum += shadowTap(fc, st + ax * float(i) + ay * float(j), ref);
            }
        }
        return sum / 9.0;
    }
    // Hard: bilinear 2x2 comparison.
    vec2 tc = st / texelUv - 0.5;
    vec2 fr = fract(tc);
    vec2 base = (floor(tc) + 0.5) * texelUv;
    float a = shadowTap(fc, base, ref);
    float b = shadowTap(fc, base + vec2(texelUv, 0.0), ref);
    float c2 = shadowTap(fc, base + vec2(0.0, texelUv), ref);
    float d = shadowTap(fc, base + vec2(texelUv, texelUv), ref);
    return mix(mix(a, b, fr.x), mix(c2, d, fr.x), fr.y);
}

// 1 = lit, 0 = shadowed, for a point (relative to the eye, on the 3D globe) with
// normal N and cosine L of the angle to the Sun.
float shadowFactor(vec3 pos, vec3 N, float cosL, vec2 fragCoord)
{
    if (u_shadowParams.x < 0.5)
    {
        return 1.0;
    }
    float viewDepth = dot(pos, u_shadowForward.xyz);
    int count = int(u_shadowAtlas.x + 0.5);
    float splits[4];
    splits[0] = u_shadowSplits.x;
    splits[1] = u_shadowSplits.y;
    splits[2] = u_shadowSplits.z;
    splits[3] = u_shadowSplits.w;

    int cascade = -1;
    for (int i = 0; i < 4; ++i)
    {
        if (i < count && cascade < 0 && viewDepth < splits[i])
        {
            cascade = i;
        }
    }
    if (cascade < 0)
    {
        return 1.0;
    }

    float lit = shadowInCascade(cascade, pos, N, cosL, fragCoord);
    float start = cascade > 0 ? splits[cascade - 1] : 0.0;
    float width = (splits[cascade] - start) * u_shadowAtlas.y;
    float t = clamp((viewDepth - (splits[cascade] - width)) / max(width, 1e-3), 0.0, 1.0);
    if (t > 0.0)
    {
        // Into the next cascade, or out of range after the last one.
        float next = cascade + 1 < count ? shadowInCascade(cascade + 1, pos, N, cosL, fragCoord) : 1.0;
        lit = mix(lit, next, t);
    }
    return mix(1.0, lit, u_shadowForward.w);
}

#endif
