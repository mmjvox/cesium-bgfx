$input v_texcoord0

#include <bgfx_shader.sh>

uniform vec4 u_skyForward;   // xyz = camera forward ECEF
uniform vec4 u_skyRight;     // xyz = camera right ECEF, w = tan(fovY * 0.5) * aspect
uniform vec4 u_skyUp;        // xyz = camera up ECEF,    w = tan(fovY * 0.5)
uniform vec4 u_skyLocalUp;   // xyz = local ellipsoid up at camera, w = altitudeMeters
uniform vec4 u_skySunDir;    // xyz = sun direction ECEF, w = originBottomLeft (>0.5 for GL)

void main()
{
    vec2 ndc = v_texcoord0 * 2.0 - 1.0;
    if (u_skySunDir.w < 0.5) {
        // Direct3D / Vulkan / Metal top-left origin: flip Y so +1 is top of screen
        ndc.y = -ndc.y;
    }

    vec3 rayDir = normalize(
        u_skyForward.xyz +
        u_skyRight.xyz * (ndc.x * u_skyRight.w) +
        u_skyUp.xyz    * (ndc.y * u_skyUp.w));

    float altFade = 1.0 - smoothstep(30000.0, 1500000.0, u_skyLocalUp.w);
    float upDot = dot(rayDir, normalize(u_skyLocalUp.xyz));

    // Rayleigh-inspired atmospheric gradient
    vec3 spaceBlack  = vec3(0.015, 0.025, 0.055);
    vec3 zenithBlue  = vec3(0.11,  0.28,  0.58);
    vec3 horizonGlow = vec3(0.58,  0.75,  0.93);

    float horizonBand = pow(clamp(1.0 - abs(upDot), 0.0, 1.0), 5.0);
    float skyAmount   = smoothstep(-0.15, 0.45, upDot);

    vec3 atmoColor = mix(spaceBlack, zenithBlue, skyAmount * altFade);
    atmoColor = mix(atmoColor, horizonGlow, horizonBand * altFade * 0.85);

    // Subtle sun glow
    float sunDot = max(dot(rayDir, normalize(u_skySunDir.xyz)), 0.0);
    vec3 sunGlow = vec3(1.0, 0.92, 0.78) * pow(sunDot, 64.0) * 0.65 * (0.35 + 0.65 * altFade);
    vec3 sunDisc = vec3(1.0, 0.98, 0.90) * smoothstep(0.9993, 0.9997, sunDot) * 2.0;

    gl_FragColor = vec4(atmoColor + sunGlow + sunDisc, 1.0);
}
