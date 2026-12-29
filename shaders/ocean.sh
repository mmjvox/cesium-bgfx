#ifndef OCEAN_SH
#define OCEAN_SH

// Animated ocean surface: a sum of travelling waves with fixed 3D wave vectors
// (so the pattern stays put on the Earth as the camera moves), Fresnel sky
// reflection, sun glint and shoreline foam.

uniform vec4 u_oceanPhase0;  // phase offset of waves 0..3 (radians, from the camera position and time)
uniform vec4 u_oceanPhase1;  // phase offset of waves 4..5, zw unused
uniform vec4 u_oceanParams;  // x wave amplitude, y foam, z reflection strength, w specular strength
uniform vec4 u_oceanShallow; // rgb shallow colour (linear)
uniform vec4 u_oceanDeep;    // rgb deep colour (linear), w sea level (m)

// Wave gradient in the tangent plane of N at `p` (metres relative to the eye).
// `fade` (0..1) removes the small waves that would alias in the distance.
vec3 oceanWaveNormal(vec3 p, vec3 N, float fade)
{
    // Unit wave directions spread over the sphere; wavelengths 130 m .. 2.6 m.
    vec3 dirs[6];
    dirs[0] = normalize(vec3(0.82, 0.31, 0.48));
    dirs[1] = normalize(vec3(-0.35, 0.74, 0.57));
    dirs[2] = normalize(vec3(0.21, -0.61, 0.76));
    dirs[3] = normalize(vec3(-0.78, -0.25, 0.57));
    dirs[4] = normalize(vec3(0.55, 0.12, -0.83));
    dirs[5] = normalize(vec3(-0.12, 0.93, 0.35));
    float len[6];
    len[0] = 130.0; len[1] = 61.0; len[2] = 27.0; len[3] = 12.0; len[4] = 5.5; len[5] = 2.6;
    float phases[6];
    phases[0] = u_oceanPhase0.x; phases[1] = u_oceanPhase0.y; phases[2] = u_oceanPhase0.z;
    phases[3] = u_oceanPhase0.w; phases[4] = u_oceanPhase1.x; phases[5] = u_oceanPhase1.y;

    vec3 grad = vec3_splat(0.0);
    for (int i = 0; i < 6; ++i)
    {
        float k = 6.2831853 / len[i];
        float amp = len[i] * 0.012 * (i >= 3 ? fade : 1.0);
        float ph = k * dot(dirs[i], p) + phases[i];
        grad += dirs[i] * (amp * k * cos(ph));
    }
    grad -= N * dot(grad, N); // keep the tangent component only
    return normalize(N - grad * u_oceanParams.x);
}

// Cheap analytic sky for reflections.
vec3 oceanSkyColor(vec3 dir, vec3 up, vec3 sunDir, vec3 sunColor)
{
    float h = clamp(dot(dir, up), 0.0, 1.0);
    vec3 horizon = vec3(0.50, 0.66, 0.86);
    vec3 zenith = vec3(0.12, 0.28, 0.62);
    vec3 sky = mix(horizon, zenith, pow(h, 0.45));
    float sunAmount = pow(max(dot(dir, sunDir), 0.0), 24.0);
    return (sky + sunColor * sunAmount * 0.35) * 0.9;
}

// Periodic (512) value noise in 3D for the foam: the CPU passes the eye position
// reduced modulo the period, so the pattern stays on the Earth.
uniform vec4 u_oceanFoam;

float oceanHash(vec3 p)
{
    p = mod(p, vec3_splat(512.0));
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

float oceanNoise3(vec3 x)
{
    vec3 i = floor(x);
    vec3 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(oceanHash(i), oceanHash(i + vec3(1.0, 0.0, 0.0)), f.x),
                   mix(oceanHash(i + vec3(0.0, 1.0, 0.0)), oceanHash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
               mix(mix(oceanHash(i + vec3(0.0, 0.0, 1.0)), oceanHash(i + vec3(1.0, 0.0, 1.0)), f.x),
                   mix(oceanHash(i + vec3(0.0, 1.0, 1.0)), oceanHash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);
}

#endif
