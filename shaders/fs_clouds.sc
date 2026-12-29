$input v_texcoord0

#include <bgfx_shader.sh>
#include "hdr.sh"
#include "clouds.sh"

// A layer of clouds between two shells around the Earth, marched along the view
// ray and lit by the Sun (with a self-shadow estimate and the atmosphere's haze).
// Blended over the scene (premultiplied alpha) and depth-tested with the depth of
// the first cloud sample, so terrain and models in front of the cloud hide it.

uniform vec4 u_skyForward;
uniform vec4 u_skyRight;
uniform vec4 u_skyUp;
uniform vec4 u_cloudView; // x 1 if the clip depth range is [-1, 1] (OpenGL), y time

float henyeyGreenstein(float mu, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * ATMO_PI * pow(max(1.0 + g2 - 2.0 * g * mu, 1e-3), 1.5));
}

void main()
{
    vec2 ndc = v_texcoord0 * 2.0 - 1.0;
    vec3 rayDir = normalize(
        u_skyForward.xyz +
        u_skyRight.xyz * (ndc.x * u_skyRight.w) +
        u_skyUp.xyz    * (ndc.y * u_skyUp.w));
    vec3 d = atmoScale(rayDir);
    float scale = length(d);
    d /= scale;
    vec3 L = normalize(atmoScale(u_atmoSun.xyz));

    vec3 o = u_atmoCam.xyz;
    float R0 = u_atmoCam.w + u_cloudA.z;
    float R1 = R0 + u_cloudA.w;
    float oh = length(o);

    vec2 outer = atmoRaySphere(o, d, R1);
    vec2 inner = atmoRaySphere(o, d, R0);
    float a = 0.0;
    float b = 0.0;
    if (outer.y <= 0.0)
    {
        discard;
    }
    if (oh > R1)
    {
        if (outer.x <= 0.0)
        {
            discard;
        }
        a = outer.x;
        b = inner.x > 0.0 ? inner.x : outer.y;
    }
    else if (oh > R0)
    {
        a = 0.0;
        b = inner.x > 0.0 ? inner.x : outer.y;
    }
    else
    {
        a = max(inner.y, 0.0);
        b = outer.y;
    }
    // Far clouds along the horizon dissolve into the haze.
    b = min(b, a + 250000.0);
    if (b <= a)
    {
        discard;
    }

    const int STEPS = 12;
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float dt = (b - a) / float(STEPS);
    vec3 midPoint = o + d * (0.5 * (a + b));
    vec3 sunLight = u_atmoSun.w * atmoSunTransmittance(midPoint, L);
    float mu = dot(d, L);
    float phase = mix(henyeyGreenstein(mu, 0.55), henyeyGreenstein(mu, -0.2), 0.3) * 4.0 * ATMO_PI * 0.25;
    vec3 ambientSky = vec3(0.35, 0.45, 0.62) * dot(sunLight, vec3_splat(0.3333)) * 0.12 + vec3(0.004, 0.005, 0.008);

    float transmittance = 1.0;
    vec3 color = vec3_splat(0.0);
    float firstHit = -1.0;
    for (int i = 0; i < STEPS; ++i)
    {
        float t = a + dt * (float(i) + jitter);
        vec3 p = o + d * t;
        float dens = cloudDensity(p);
        if (dens > 0.01)
        {
            if (firstHit < 0.0)
            {
                firstHit = t;
            }
            float sigma = dens * 3.0 / max(u_cloudA.w, 1.0);
            float stepT = exp(-sigma * dt);
            float toSun = cloudDensity(p + L * (0.35 * u_cloudA.w)) + cloudDensity(p + L * (0.8 * u_cloudA.w));
            float sunVisible = exp(-toSun * 1.6);
            vec3 lightColor = sunLight * sunVisible * phase + ambientSky * (1.0 - 0.5 * toSun);
            color += transmittance * (1.0 - stepT) * lightColor;
            transmittance *= stepT;
            if (transmittance < 0.02)
            {
                break;
            }
        }
    }
    float alpha = (1.0 - transmittance) * u_cloudC.x;
    if (firstHit < 0.0 || alpha < 0.004)
    {
        discard;
    }

    // Haze between the camera and the cloud.
    vec3 airT;
    vec3 air = atmoScatter(o, d, firstHit, L, 6, 2, airT);
    color = color * airT * (u_cloudC.x) + air * alpha;

    // Depth of the cloud, from its eye-relative position (ECEF axes).
    vec3 relScaled = d * firstHit;
    vec3 rel = vec3(relScaled.x, relScaled.y, relScaled.z / ATMO_FLATTENING);
    vec4 clip = mul(u_viewProj, vec4(rel, 1.0));
    float z = clip.z / clip.w;
    gl_FragDepth = u_cloudView.x > 0.5 ? z * 0.5 + 0.5 : z;
    gl_FragColor = vec4(sceneOutput(color), alpha);
}
