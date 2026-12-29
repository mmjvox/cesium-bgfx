#ifndef ATMOSPHERE_SH
#define ATMOSPHERE_SH

// Rayleigh + Mie single scattering (after Nishita et al.), in "scaled space":
// ECEF with z multiplied by a / b, which turns the WGS84 ellipsoid into a sphere
// of radius a, so the atmosphere follows the true shape of the Earth.

#define ATMO_FLATTENING 1.003364
#define ATMO_MAX_STEPS 16
#define ATMO_PI 3.14159265359

uniform vec4 u_atmoCam;    // xyz camera in scaled planet-centred metres, w planet radius a
uniform vec4 u_atmoParams; // x physical (> 0.5), y rayleigh scale, z mie scale, w mie anisotropy g
uniform vec4 u_atmoSun;    // xyz sun direction (ECEF, unit), w sun radiance
uniform vec4 u_atmoShell;  // x atmosphere thickness (m)

vec3 atmoScale(vec3 v)
{
    return vec3(v.x, v.y, v.z * ATMO_FLATTENING);
}

// Distances along the ray to the sphere: (near, far); far < near when it misses.
vec2 atmoRaySphere(vec3 o, vec3 d, float r)
{
    float b = dot(o, d);
    float c = dot(o, o) - r * r;
    float h = b * b - c;
    if (h < 0.0)
    {
        return vec2(1.0, -1.0);
    }
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

// In-scattered radiance along the ray (scaled-space origin o, unit direction d)
// for `tMax` metres, and the transmittance of that segment. `L` is the unit
// direction to the Sun. A ray that hits the planet ends there.
vec3 atmoScatter(vec3 o, vec3 d, float tMax, vec3 L, int steps, int lightSteps, out vec3 transmittance)
{
    transmittance = vec3_splat(1.0);
    float Rp = u_atmoCam.w;
    float Ra = Rp + u_atmoShell.x;
    vec2 ta = atmoRaySphere(o, d, Ra);
    if (ta.y < 0.0)
    {
        return vec3_splat(0.0);
    }
    float t0 = max(ta.x, 0.0);
    float t1 = min(ta.y, tMax);
    vec2 tp = atmoRaySphere(o, d, Rp);
    if (tp.x > 0.0)
    {
        t1 = min(t1, tp.x);
    }
    if (t1 <= t0)
    {
        return vec3_splat(0.0);
    }

    const vec3 betaR = vec3(5.8e-6, 13.5e-6, 33.1e-6);
    const float betaM = 21e-6;
    const float hR = 8000.0;
    const float hM = 1200.0;
    vec3 bR = betaR * u_atmoParams.y;
    float bM = betaM * u_atmoParams.z;
    float g = u_atmoParams.w;

    float mu = dot(d, L);
    float phaseR = 3.0 / (16.0 * ATMO_PI) * (1.0 + mu * mu);
    float phaseM = 3.0 / (8.0 * ATMO_PI) * ((1.0 - g * g) * (1.0 + mu * mu)) /
                   ((2.0 + g * g) * pow(max(1.0 + g * g - 2.0 * g * mu, 1e-4), 1.5));

    float ds = (t1 - t0) / float(steps);
    vec3 sumR = vec3_splat(0.0);
    vec3 sumM = vec3_splat(0.0);
    float odR = 0.0;
    float odM = 0.0;
    for (int i = 0; i < ATMO_MAX_STEPS; ++i)
    {
        if (i >= steps)
        {
            break;
        }
        vec3 p = o + d * (t0 + ds * (float(i) + 0.5));
        float h = max(length(p) - Rp, 0.0);
        float hr = exp(-h / hR) * ds;
        float hm = exp(-h / hM) * ds;
        odR += hr;
        odM += hm;

        // Is the sample in the planet's shadow?
        vec2 tShadow = atmoRaySphere(p, L, Rp);
        if (tShadow.x > 0.0)
        {
            continue;
        }
        vec2 tl = atmoRaySphere(p, L, Ra);
        float dl = max(tl.y, 0.0) / float(lightSteps);
        float odLR = 0.0;
        float odLM = 0.0;
        for (int j = 0; j < 8; ++j)
        {
            if (j >= lightSteps)
            {
                break;
            }
            vec3 q = p + L * (dl * (float(j) + 0.5));
            float hq = max(length(q) - Rp, 0.0);
            odLR += exp(-hq / hR) * dl;
            odLM += exp(-hq / hM) * dl;
        }
        vec3 tau = bR * (odR + odLR) + vec3_splat(bM * 1.1 * (odM + odLM));
        vec3 att = exp(-tau);
        sumR += att * hr;
        sumM += att * hm;
    }
    transmittance = exp(-(bR * odR + vec3_splat(bM * 1.1 * odM)));
    return u_atmoSun.w * (sumR * bR * phaseR + sumM * bM * phaseM);
}

// Fraction of the sunlight that reaches the point (scaled space): the Sun's
// colour at sunset, black in the planet's shadow.
vec3 atmoSunTransmittance(vec3 p, vec3 L)
{
    float Rp = u_atmoCam.w;
    float Ra = Rp + u_atmoShell.x;
    vec2 tShadow = atmoRaySphere(p, L, Rp);
    if (tShadow.x > 0.0)
    {
        return vec3_splat(0.0);
    }
    vec2 tl = atmoRaySphere(p, L, Ra);
    float dl = max(tl.y, 0.0) / 6.0;
    float odR = 0.0;
    float odM = 0.0;
    for (int j = 0; j < 6; ++j)
    {
        vec3 q = p + L * (dl * (float(j) + 0.5));
        float hq = max(length(q) - Rp, 0.0);
        odR += exp(-hq / 8000.0) * dl;
        odM += exp(-hq / 1200.0) * dl;
    }
    return exp(-(vec3(5.8e-6, 13.5e-6, 33.1e-6) * u_atmoParams.y * odR + vec3_splat(21e-6 * 1.1 * u_atmoParams.z * odM)));
}

#endif
