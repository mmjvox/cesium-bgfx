#ifndef CLOUDS_SH
#define CLOUDS_SH

// Procedural cloud density in scaled space (see atmosphere.sh), shared by the
// cloud pass and the cloud shadows on the terrain.
#include "atmosphere.sh"

SAMPLER2D(s_cloudTex, 12);

uniform vec4 u_cloudA; // x clouds on (> 0.5), y coverage, z base altitude (m), w thickness (m)
uniform vec4 u_cloudB; // xyz wind offset (m, scaled space), w feature frequency (1/m)
uniform vec4 u_cloudC; // x opacity, y has texture (> 0.5), z cloud shadows on terrain (> 0.5), w shadow strength

float cloudHash(vec3 p)
{
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float cloudNoise(vec3 x)
{
    vec3 i = floor(x);
    vec3 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = cloudHash(i);
    float n100 = cloudHash(i + vec3(1.0, 0.0, 0.0));
    float n010 = cloudHash(i + vec3(0.0, 1.0, 0.0));
    float n110 = cloudHash(i + vec3(1.0, 1.0, 0.0));
    float n001 = cloudHash(i + vec3(0.0, 0.0, 1.0));
    float n101 = cloudHash(i + vec3(1.0, 0.0, 1.0));
    float n011 = cloudHash(i + vec3(0.0, 1.0, 1.0));
    float n111 = cloudHash(i + vec3(1.0, 1.0, 1.0));
    return mix(mix(mix(n000, n100, f.x), mix(n010, n110, f.x), f.y),
               mix(mix(n001, n101, f.x), mix(n011, n111, f.x), f.y), f.z);
}

float cloudFbm(vec3 p)
{
    float a = 0.5;
    float s = 0.0;
    for (int i = 0; i < 4; ++i)
    {
        s += a * cloudNoise(p);
        p = p * 2.03 + vec3(17.1, 5.3, 9.7);
        a *= 0.5;
    }
    return s;
}

// Density in [0, 1] at a point of the cloud layer (scaled planet-centred metres).
float cloudDensity(vec3 p)
{
    float height = (length(p) - u_atmoCam.w - u_cloudA.z) / max(u_cloudA.w, 1.0);
    if (height < 0.0 || height > 1.0)
    {
        return 0.0;
    }
    float n = cloudFbm((p + u_cloudB.xyz) * u_cloudB.w);
    if (u_cloudC.y > 0.5)
    {
        vec3 dir = normalize(p);
        vec2 uv = vec2(atan2(dir.y, dir.x) / (2.0 * ATMO_PI) + 0.5, 0.5 - asin(clamp(dir.z, -1.0, 1.0)) / ATMO_PI);
        n *= 0.25 + 1.5 * texture2DLod(s_cloudTex, uv, 0.0).r;
    }
    float cover = clamp(u_cloudA.y, 0.0, 1.0);
    float d = smoothstep(1.0 - cover, 1.0 - cover + 0.3, n);
    // Rounded bottom and wispy top.
    d *= smoothstep(0.0, 0.18, height) * (1.0 - smoothstep(0.55, 1.0, height));
    return d;
}

// 1 = lit, 0 = in the shadow of a cloud: the Sun's ray from `p` through the layer.
float cloudShadow(vec3 p, vec3 L)
{
    if (u_cloudC.z < 0.5)
    {
        return 1.0;
    }
    float mid = u_atmoCam.w + u_cloudA.z + 0.5 * u_cloudA.w;
    vec2 t = atmoRaySphere(p, L, mid);
    if (t.y <= 0.0)
    {
        return 1.0;
    }
    vec3 q = p + L * t.y;
    // Sun rays slanted through the layer cross more of it.
    float slant = 1.0 / max(dot(normalize(q), L), 0.15);
    float density = cloudDensity(q) * u_cloudC.x;
    return mix(1.0, exp(-density * 2.5 * min(slant, 4.0)), u_cloudC.w);
}

#endif
