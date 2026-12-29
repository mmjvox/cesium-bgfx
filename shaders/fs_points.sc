$input v_worldPos, v_normal, v_color0, v_styleColor, v_pointExtra

// Point cloud fragments: round, optionally lit, clipped, styled. Compiled twice;
// POINTS_EDL also writes the eye depth for the eye-dome lighting pass.
#include <bgfx_shader.sh>
#include "clipping.sh"
#include "hdr.sh"

uniform vec4 u_sunDirIntensity;   // xyz = sun direction (ECEF), w = intensity
uniform vec4 u_sunColorAmbient;   // xyz = sun colour, w = ambient strength
uniform vec4 u_cameraUp;          // xyz = local up
uniform vec4 u_pointParams1;      // z = lit (> 0.5)
uniform vec4 u_styleParams;       // x style active, y blend mode, z mix amount

vec3 srgbToLinear(vec3 c) { return pow(max(c, vec3_splat(0.0)), vec3_splat(2.2)); }
vec3 linearToSrgb(vec3 c) { return pow(max(c, vec3_splat(0.0)), vec3_splat(1.0 / 2.2)); }

void main()
{
    float clipEdge = clipFragment(v_worldPos);

#if BGFX_SHADER_LANGUAGE_GLSL
    // Round points.
    vec2 pc = gl_PointCoord * 2.0 - 1.0;
    if (dot(pc, pc) > 1.0)
    {
        discard;
    }
#endif

    vec4 base = v_color0;
    if (u_styleParams.x > 0.5)
    {
        if (v_styleColor.a < 0.003)
        {
            discard;
        }
        if (u_styleParams.y < 0.5)
        {
            base.rgb *= v_styleColor.rgb;
        }
        else if (u_styleParams.y < 1.5)
        {
            base.rgb = v_styleColor.rgb;
        }
        else
        {
            base.rgb = mix(base.rgb, v_styleColor.rgb, u_styleParams.z);
        }
    }

    vec3 color = srgbToLinear(base.rgb);
    if (u_pointParams1.z > 0.5)
    {
        // Two-sided diffuse + hemispheric ambient.
        vec3 N = normalize(v_normal);
        vec3 L = normalize(u_sunDirIntensity.xyz);
        float ndl = abs(dot(N, L));
        float hemi = 0.5 + 0.5 * dot(N, normalize(u_cameraUp.xyz));
        vec3 ambient = mix(vec3(0.14, 0.13, 0.12), vec3(0.32, 0.44, 0.62), hemi) * u_sunColorAmbient.w;
        color = color * (ambient + u_sunColorAmbient.rgb * u_sunDirIntensity.w * ndl * 0.3183);
    }
    vec3 outColor = linearToSrgb(color);
    outColor = mix(outColor, u_clipEdgeColor.rgb, clipEdge * u_clipEdgeColor.a);

#ifdef POINTS_EDL
    gl_FragData[0] = vec4(outColor, 1.0); // display colour: the eye-dome pass converts it
#else
    gl_FragData[0] = vec4(uiColor(outColor), 1.0);
#endif
#ifdef POINTS_EDL
    gl_FragData[1] = vec4(v_pointExtra.x, 0.0, 0.0, 1.0);
#endif
}
