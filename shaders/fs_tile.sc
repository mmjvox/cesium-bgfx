$input v_worldPos, v_normal, v_tangent, v_texcoord0, v_overlayUv, v_overlayUv2, v_color0, v_uvSet1, v_styleColor

#include <bgfx_shader.sh>
#include "clipping.sh"
#include "hdr.sh"
#include "atmosphere.sh"
#include "clouds.sh"
#include "shadow.sh"
#include "ocean.sh"
#include "analysis.sh"

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_texMetallicRoughness, 1);
SAMPLER2D(s_texNormal, 2);
SAMPLER2D(s_texEmissive, 3);
SAMPLER2D(s_texOverlay0, 4);
SAMPLER2D(s_texOverlay1, 5);
SAMPLER2D(s_texOcclusion, 6);
SAMPLER2D(s_texOverlay2, 7);
SAMPLER2D(s_texOverlay3, 8);
// (slot 9: shadow atlas, shadow.sh; 12: clouds, clouds.sh)
SAMPLER2D(s_texNightLights, 10);
SAMPLER2D(s_texWaterMask, 11);

uniform vec4 u_baseColorFactor;
uniform vec4 u_pbrFactors;         // x = metallic, y = roughness, z = normalScale, w = normal map mode (0 = none, 1 = vertex tangents, 2 = screen-space derivative frame)
uniform vec4 u_emissiveFactor;     // xyz = emissive factor, w = unused
uniform vec4 u_materialFlags;      // x = alphaCutoff (<0 = no mask), y = unlit (>0.5), z = blend (>0.5)
uniform vec4 u_sunDirIntensity;    // xyz = world/ECEF-relative normalized sun dir, w = sun intensity
uniform vec4 u_sunColorAmbient;    // xyz = sun color, w = hemispheric ambient strength
// Imagery layers, bottom to top. A layer's texture coordinates are one of four sets.
uniform vec4 u_ovTransform[4];     // xy = translation, zw = scale
uniform vec4 u_ovParams0[4];       // x = alpha, y = brightness, z = contrast, w = hue (radians)
uniform vec4 u_ovParams1[4];       // x = saturation, y = gamma, z = split (-1 left, 0 none, +1 right), w = 0 off, else 1 + texture coordinate set
uniform vec4 u_splitParams;        // x = split position (0..1 of the view width)
uniform vec4 u_overlayFlags;       // z = camAltitude, w = fogDensity
uniform vec4 u_styleParams;        // x style active (> 0.5), y blend mode (0 highlight, 1 replace, 2 mix), z mix amount, w cell count
uniform vec4 u_uvSets;            // which UV set (0 = TEXCOORD slot 0, 1 = slot 1) each texture uses: x base color, y metallic-roughness, z normal, w occlusion
uniform vec4 u_uvSets2;           // x = emissive UV set, y = occlusion strength, z = hasOcclusion (>0.5)
uniform vec4 u_cameraUp;           // xyz = camera/local up direction in ECEF, w = unused
// Globe translucency / underground (only for the globe's own tiles, not models).
uniform vec4 u_globeParams;        // x = front face alpha, y = back face alpha, z = camera is underground (>0.5), w = apply to this draw (>0.5)
uniform vec4 u_globeFade;          // distance fade of the globe's alpha: x near (m), y far (m), z alpha at near, w alpha at far
uniform vec4 u_undergroundColor;   // rgba seen on the underside of the globe from underground
uniform vec4 u_undergroundFade;    // distance fade of undergroundColor.a, as u_globeFade

uniform vec4 u_surfaceFx;         // x = globe tile (surface effects apply, > 0.5), y = night lights on, z = night lights intensity, w = procedural night lights (> 0.5)
uniform vec4 u_waterParams;       // x = water: 0 unknown, 1 all water, 2 all land, 3 mask texture; y = procedural coastline (> 0.5), z = sea level (m), w = ocean on
uniform vec4 u_eyeEcef;           // xyz = eye position in ECEF (m)

// A macro, not a global const: HLSL turns a non-static global const into a constant-buffer
// entry that is never uploaded (it reads 0 on Direct3D).
#define PI 3.14159265359

vec3 srgbToLinear(vec3 c)
{
    return pow(max(c, vec3_splat(0.0)), vec3_splat(2.2));
}

vec3 linearToSrgb(vec3 c)
{
    return pow(max(c, vec3_splat(0.0)), vec3_splat(1.0 / 2.2));
}

vec3 acesToneMap(vec3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

float distributionGGX(vec3 N, vec3 H, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    return a2 / max(PI * denom * denom, 1e-5);
}

float geometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}

float geometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
    return geometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           geometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

// cesium-native overlay coordinates have v = 0 at the south edge, while the
// raster images are stored north row first.
vec2 overlayTexCoord(vec2 uv, vec4 transform)
{
    vec2 st = uv * transform.zw + transform.xy;
    return vec2(st.x, 1.0 - st.y);
}

// Colour adjustments of an imagery layer, in display (sRGB) space as CesiumJS does.
vec3 adjustImagery(vec3 rgb, vec4 p0, vec4 p1)
{
    rgb *= p0.y;                                        // brightness
    rgb = (rgb - 0.5) * p0.z + 0.5;                     // contrast
    if (abs(p0.w) > 1e-4)                               // hue rotation about the grey axis (YIQ)
    {
        float c = cos(p0.w);
        float s = sin(p0.w);
        vec3 yiq = vec3(dot(rgb, vec3(0.299, 0.587, 0.114)),
                        dot(rgb, vec3(0.596, -0.274, -0.322)),
                        dot(rgb, vec3(0.211, -0.523, 0.312)));
        yiq.yz = vec2(c * yiq.y - s * yiq.z, s * yiq.y + c * yiq.z);
        rgb = vec3(dot(yiq, vec3(1.0, 0.956, 0.621)),
                   dot(yiq, vec3(1.0, -0.272, -0.647)),
                   dot(yiq, vec3(1.0, -1.106, 1.703)));
    }
    float grey = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
    rgb = mix(vec3_splat(grey), rgb, p1.x);             // saturation
    rgb = pow(max(rgb, vec3_splat(0.0)), vec3_splat(1.0 / max(p1.y, 1e-3))); // gamma
    return clamp(rgb, 0.0, 1.0);
}

// 1 where the layer is drawn: everywhere, or on its side of the split divider.
float splitMask(float direction, float fragX)
{
    if (abs(direction) < 0.5)
    {
        return 1.0;
    }
    float x = fragX / max(u_viewRect.z, 1.0);
    return direction < 0.0 ? (x < u_splitParams.x ? 1.0 : 0.0) : (x >= u_splitParams.x ? 1.0 : 0.0);
}

vec2 pickOverlayUv(float set, vec4 uvA, vec4 uvB)
{
    return set < 0.5 ? uvA.xy : (set < 1.5 ? uvA.zw : (set < 2.5 ? uvB.xy : uvB.zw));
}

vec3 blendImagery(vec3 base, vec4 texel, int i, float fragX)
{
    float a = texel.a * u_ovParams0[i].x * splitMask(u_ovParams1[i].z, fragX);
    return mix(base, srgbToLinear(adjustImagery(texel.rgb, u_ovParams0[i], u_ovParams1[i])), a);
}

vec3 fresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Distance & altitude-scaled atmospheric horizon haze (aerial perspective)
vec3 applyHaze(vec3 color, float dist, vec3 worldPos)
{
    if (u_atmoParams.x > 0.5)
    {
        // Aerial perspective: in-scattering and extinction along the view ray.
        vec3 rel = atmoScale(worldPos);
        float len = length(rel);
        vec3 transmittance;
        vec3 inscatter = atmoScatter(u_atmoCam.xyz, rel / max(len, 1e-3), len, normalize(atmoScale(u_atmoSun.xyz)), 6, 2, transmittance);
        return color * transmittance + inscatter;
    }
    float altFade = 1.0 - smoothstep(50000.0, 2000000.0, u_overlayFlags.z);
    float fogFactor = (1.0 - exp(-dist * u_overlayFlags.w)) * altFade * 0.75;
    vec3 horizonColor = srgbToLinear(vec3(0.55, 0.72, 0.90));
    return mix(color, horizonColor, clamp(fogFactor, 0.0, 0.85));
}

// Alpha at `dist` meters: `fade.z` up to fade.x, `fade.w` from fade.y, linear in
// between. A zero-width range is a constant.
float fadeByDistance(vec4 fade, float dist)
{
    float t = clamp((dist - fade.x) / max(fade.y - fade.x, 1e-3), 0.0, 1.0);
    return mix(fade.z, fade.w, t);
}

// The globe seen from outside is front-facing; its underside (from underground,
// or through a translucent surface) is back-facing. Returns the alpha factor;
// `under` says the pixel shows the underground colour instead of the surface.
float globeAlpha(bool frontFacing, float dist, out float under)
{
    under = 0.0;
    if (u_globeParams.w < 0.5) {
        return 1.0;
    }
    if (frontFacing) {
        return u_globeParams.x * fadeByDistance(u_globeFade, dist);
    }
    if (u_globeParams.z > 0.5) {
        under = 1.0;
        return u_undergroundColor.a * fadeByDistance(u_undergroundFade, dist);
    }
    return u_globeParams.y * fadeByDistance(u_globeFade, dist);
}

vec2 selectUv(float set, vec2 uv0, vec2 uv1)
{
    return set > 0.5 ? uv1 : uv0;
}

void main()
{
    vec2 uvBase = selectUv(u_uvSets.x, v_texcoord0, v_uvSet1);
    vec2 uvMR   = selectUv(u_uvSets.y, v_texcoord0, v_uvSet1);
    vec2 uvNorm = selectUv(u_uvSets.z, v_texcoord0, v_uvSet1);
    vec2 uvOcc  = selectUv(u_uvSets.w, v_texcoord0, v_uvSet1);
    vec2 uvEmis = selectUv(u_uvSets2.x, v_texcoord0, v_uvSet1);

    // Screen-space derivatives must be taken before any divergent control flow.
    vec3 dPosDx = dFdx(v_worldPos);
    vec3 dPosDy = dFdy(v_worldPos);
    vec2 dUvDx  = dFdx(uvNorm);
    vec2 dUvDy  = dFdy(uvNorm);

    vec4 texBase = texture2D(s_texColor, uvBase);
    vec4 baseColor = vec4(srgbToLinear(texBase.rgb), texBase.a) * u_baseColorFactor * v_color0;

    if (u_materialFlags.x >= 0.0 && baseColor.a < u_materialFlags.x) {
        discard;
    }
    // Clipping planes / polygons: cut away, and tint a band along the cut.
    float clipEdge = clipFragment(v_worldPos);

    float alpha = u_materialFlags.z > 0.5 ? baseColor.a : 1.0;
    float underground = 0.0;
    alpha *= globeAlpha(gl_FrontFacing, length(v_worldPos), underground);
    if (alpha < 0.003) {
        discard;
    }

    // Drape the imagery layers (converted to linear), bottom layer first. The
    // texture reads are uniform per draw; only the blend depends on the pixel.
    if (u_ovParams1[0].w > 0.5)
    {
        vec2 uv = overlayTexCoord(pickOverlayUv(u_ovParams1[0].w - 1.0, v_overlayUv, v_overlayUv2), u_ovTransform[0]);
        baseColor.rgb = blendImagery(baseColor.rgb, texture2D(s_texOverlay0, uv), 0, gl_FragCoord.x);
    }
    if (u_ovParams1[1].w > 0.5)
    {
        vec2 uv = overlayTexCoord(pickOverlayUv(u_ovParams1[1].w - 1.0, v_overlayUv, v_overlayUv2), u_ovTransform[1]);
        baseColor.rgb = blendImagery(baseColor.rgb, texture2D(s_texOverlay1, uv), 1, gl_FragCoord.x);
    }
    if (u_ovParams1[2].w > 0.5)
    {
        vec2 uv = overlayTexCoord(pickOverlayUv(u_ovParams1[2].w - 1.0, v_overlayUv, v_overlayUv2), u_ovTransform[2]);
        baseColor.rgb = blendImagery(baseColor.rgb, texture2D(s_texOverlay2, uv), 2, gl_FragCoord.x);
    }
    if (u_ovParams1[3].w > 0.5)
    {
        vec2 uv = overlayTexCoord(pickOverlayUv(u_ovParams1[3].w - 1.0, v_overlayUv, v_overlayUv2), u_ovTransform[3]);
        baseColor.rgb = blendImagery(baseColor.rgb, texture2D(s_texOverlay3, uv), 3, gl_FragCoord.x);
    }

    // 3D Tiles style: colour and visibility of the feature (per-vertex lookup in the vertex shader).
    if (u_styleParams.x > 0.5)
    {
        vec3 styleRgb = srgbToLinear(v_styleColor.rgb);
        if (u_styleParams.y < 0.5)
        {
            baseColor.rgb *= styleRgb;
            baseColor.a *= v_styleColor.a;
        }
        else if (u_styleParams.y < 1.5)
        {
            baseColor.rgb = styleRgb;
            baseColor.a = v_styleColor.a;
        }
        else
        {
            baseColor.rgb = mix(baseColor.rgb, styleRgb, u_styleParams.z);
            baseColor.a *= mix(1.0, v_styleColor.a, u_styleParams.z);
        }
        alpha *= v_styleColor.a;
        if (v_styleColor.a < 0.003)
        {
            discard;
        }
    }

    // KHR_materials_unlit (e.g. photogrammetry): lighting is already baked into
    // the texture, so only apply the aerial haze.
    if (u_materialFlags.y > 0.5) {
        vec3 unlitLinear = applyAnalysis(applyHaze(baseColor.rgb, length(v_worldPos), v_worldPos), v_worldPos, dPosDx, dPosDy);
        vec3 unlitColor = uiColor(linearToSrgb(unlitLinear));
        unlitColor = mix(unlitColor, uiColor(u_clipEdgeColor.rgb), clipEdge * u_clipEdgeColor.a);
        gl_FragColor = vec4(underground > 0.5 ? uiColor(u_undergroundColor.rgb) : unlitColor, alpha);
        return;
    }

    // Metallic-Roughness (glTF stores roughness in G, metallic in B)
    vec4 mrSample = texture2D(s_texMetallicRoughness, uvMR);
    float metallic  = clamp(u_pbrFactors.x * mrSample.b, 0.0, 1.0);
    float roughness = clamp(u_pbrFactors.y * mrSample.g, 0.04, 1.0);

    // Normal mapping (optional)
    vec3 N = normalize(v_normal);
    if (u_pbrFactors.w > 0.5) {
        vec3 T = vec3(0.0, 0.0, 0.0);
        vec3 B = vec3(0.0, 0.0, 0.0);
        bool frameOk = true;
        if (u_pbrFactors.w < 1.5) {
            // Tangent from the TANGENT vertex attribute.
            T = normalize(v_tangent.xyz);
            T = normalize(T - dot(T, N) * N);
            B = cross(N, T) * v_tangent.w;
        } else {
            // No tangents: cotangent frame from position and UV derivatives.
            float det = dUvDx.x * dUvDy.y - dUvDy.x * dUvDx.y;
            if (abs(det) > 1e-20) {
                vec3 Tt = (dPosDx * dUvDy.y - dPosDy * dUvDx.y) / det;
                T = normalize(Tt - dot(Tt, N) * N);
                B = cross(N, T);
            } else {
                frameOk = false;
            }
        }
        if (frameOk) {
            vec3 nSample = texture2D(s_texNormal, uvNorm).xyz * 2.0 - 1.0;
            nSample.xy *= u_pbrFactors.z;
            N = normalize(T * nSample.x + B * nSample.y + N * nSample.z);
        }
    }

    // View vector in RTE space (camera is at origin 0,0,0)
    vec3 V = normalize(-v_worldPos);
    vec3 L = normalize(u_sunDirIntensity.xyz);
    vec3 H = normalize(V + L);
    vec3 Ng = normalize(v_normal);
    vec3 upDir = normalize(u_cameraUp.xyz);
    bool globeTile = u_surfaceFx.x > 0.5;

    // Where the Sun is and what the atmosphere does to its light (sunsets, night).
    bool physicalAtmosphere = u_atmoParams.x > 0.5;
    vec3 sunScaled = normalize(atmoScale(u_atmoSun.xyz));
    vec3 pointScaled = u_atmoCam.xyz + atmoScale(v_worldPos);
    vec3 sunTint = vec3_splat(1.0);
    float dayAmbient = 1.0;
    if (physicalAtmosphere)
    {
        sunTint = atmoSunTransmittance(pointScaled, sunScaled);
        float sunElevation = dot(normalize(pointScaled), sunScaled);
        dayAmbient = mix(0.04, 1.0, smoothstep(-0.18, 0.12, sunElevation));
    }

    // Direct light visibility: cascaded shadow maps and cloud shadows.
    float NdotLg = dot(Ng, L);
    float directLit = 1.0;
    if (NdotLg > 0.0)
    {
        directLit = shadowFactor(v_worldPos, Ng, NdotLg, gl_FragCoord.xy);
    }
    if (globeTile && u_cloudA.x > 0.5)
    {
        directLit *= cloudShadow(pointScaled, sunScaled);
    }

    vec3 F0 = mix(vec3_splat(0.04), baseColor.rgb, metallic);
    float NDF = distributionGGX(N, H, roughness);
    float G   = geometrySmith(N, V, L, roughness);
    vec3  F   = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 kS = F;
    vec3 kD = (vec3_splat(1.0) - kS) * (1.0 - metallic);

    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 0.0);
    vec3 specular = (NDF * G * F) / max(4.0 * NdotV * NdotL, 0.001);

    vec3 radiance = u_sunColorAmbient.rgb * u_sunDirIntensity.w * sunTint * directLit;
    vec3 Lo = (kD * baseColor.rgb / PI + specular) * radiance * NdotL;

    // Hemispheric ambient / IBL approximation so shadowed sides remain readable
    float hemi = 0.5 + 0.5 * dot(N, upDir);
    vec3 skyAmb    = vec3(0.32, 0.44, 0.62);
    vec3 groundAmb = vec3(0.14, 0.13, 0.12);
    float occlusion = 1.0;
    if (u_uvSets2.z > 0.5) {
        occlusion = 1.0 + u_uvSets2.y * (texture2D(s_texOcclusion, uvOcc).r - 1.0);
    }
    vec3 ambient   = mix(groundAmb, skyAmb, hemi) * baseColor.rgb * u_sunColorAmbient.w * (1.0 - 0.5 * metallic) * occlusion * dayAmbient;

    // Emissive
    vec3 emissive = srgbToLinear(texture2D(s_texEmissive, uvEmis).rgb) * u_emissiveFactor.rgb;

    vec3 color = ambient + Lo + emissive;

    // Ocean: the terrain's water mask (and/or everything below the sea level)
    // becomes an animated water surface.
    if (globeTile && u_waterParams.w > 0.5)
    {
        float water = 0.0;
        if (u_waterParams.x > 2.5)
        {
            water = texture2DLod(s_texWaterMask, vec2(v_texcoord0.x, 1.0 - v_texcoord0.y), 0.0).r;
        }
        else if (u_waterParams.x > 0.5 && u_waterParams.x < 1.5)
        {
            water = 1.0;
        }
        float heightM = 0.0;
        if (u_waterParams.y > 0.5)
        {
            // Height above the ellipsoid: the camera's, the offset along the local
            // up and the curvature of the planet between the two.
            float along = dot(v_worldPos, upDir);
            float curvature = (dot(v_worldPos, v_worldPos) - along * along) / (2.0 * u_atmoCam.w);
            heightM = u_overlayFlags.z + along - curvature;
            water = max(water, 1.0 - smoothstep(u_waterParams.z - 0.6, u_waterParams.z + 1.2, heightM));
        }
        if (water > 0.004)
        {
            float dist = length(v_worldPos);
            float fade = 1.0 - smoothstep(250.0, 3500.0, dist);
            vec3 Nw = oceanWaveNormal(v_worldPos, Ng, fade);
            Nw = normalize(mix(Nw, Ng, smoothstep(12000.0, 60000.0, dist)));
            float nv = max(dot(Nw, V), 0.001);
            float fresnel = 0.02 + 0.98 * pow(1.0 - nv, 5.0);
            vec3 R = reflect(-V, Nw);
            vec3 sunColor = u_sunColorAmbient.rgb * sunTint;
            vec3 reflection = oceanSkyColor(R, upDir, L, sunColor) * u_oceanParams.z * dayAmbient;

            float shallowT = 1.0 - smoothstep(0.55, 1.0, water);
            if (u_waterParams.y > 0.5)
            {
                shallowT = max(shallowT, 1.0 - smoothstep(0.0, 14.0, max(u_waterParams.z - heightM, 0.0)));
            }
            vec3 body = mix(u_oceanDeep.rgb, u_oceanShallow.rgb, shallowT);
            float sunUp = max(dot(Ng, L), 0.0);
            vec3 bodyLit = body * (u_sunColorAmbient.w * 0.55 * dayAmbient + u_sunColorAmbient.rgb * u_sunDirIntensity.w * sunTint * directLit * sunUp * 0.30);

            // Sun glint (GGX on the wave normal).
            float rough = mix(0.05, 0.16, smoothstep(2000.0, 30000.0, dist));
            float nl = max(dot(Nw, L), 0.0);
            vec3 Hw = normalize(V + L);
            vec3 Fw = fresnelSchlick(max(dot(Hw, V), 0.0), vec3_splat(0.02));
            vec3 glint = min(distributionGGX(Nw, Hw, rough) * geometrySmith(Nw, V, L, rough) * Fw / max(4.0 * nv * max(nl, 0.02), 0.001), vec3_splat(60.0));
            glint *= u_sunColorAmbient.rgb * u_sunDirIntensity.w * sunTint * directLit * nl * u_oceanParams.w;

            // Foam on the shore (the soft edge of the mask) and on steep wave crests.
            vec3 foamP = v_worldPos * 0.55 + u_oceanFoam.xyz;
            float foamNoise = oceanNoise3(foamP) * 0.6 + oceanNoise3(foamP * 3.0 + vec3_splat(u_oceanFoam.w * 0.3)) * 0.4;
            float shore = smoothstep(0.30, 0.55, water) * (1.0 - smoothstep(0.62, 0.97, water));
            float crest = smoothstep(0.015, 0.05, 1.0 - dot(Nw, Ng)) * fade;
            float foam = clamp((shore * 1.1 + crest * 0.6) * smoothstep(0.35, 0.7, foamNoise) * u_oceanParams.y, 0.0, 1.0);
            vec3 foamColor = vec3_splat(0.9) * (u_sunColorAmbient.w * 0.5 * dayAmbient + u_sunColorAmbient.rgb * u_sunDirIntensity.w * sunTint * directLit * sunUp * 0.30);

            vec3 oceanColor = mix(bodyLit, reflection, fresnel * u_oceanParams.z) + glint;
            oceanColor = mix(oceanColor, foamColor, foam);
            color = mix(color, oceanColor, clamp(smoothstep(0.0, 0.5, water) * 1.0, 0.0, 1.0));
        }
        else
        {
            water = 0.0;
        }
    }

    color = applyHaze(color, length(v_worldPos), v_worldPos);
    color = applyAnalysis(color, v_worldPos, dPosDx, dPosDy);

    // City lights on the night side (not hazed: they are on the ground).
    if (globeTile && u_surfaceFx.y > 0.5)
    {
        vec3 pe = u_eyeEcef.xyz + v_worldPos;
        float night = 1.0 - smoothstep(-0.14, 0.05, dot(normalize(pe), normalize(u_atmoSun.xyz)));
        if (night > 0.002)
        {
            vec3 lights = vec3_splat(0.0);
            if (u_surfaceFx.w > 0.5)
            {
                float region = smoothstep(0.52, 0.72, cloudFbm(pe * 1.8e-6 + vec3(3.1, 1.7, 9.2)));
                vec3 cell = pe / 3200.0;
                vec3 inCell = fract(cell) - 0.5;
                float h = cloudHash(floor(cell));
                float on = step(1.0 - region * 0.45, h) * (1.0 - smoothstep(0.0, 0.42, length(inCell)));
                lights = vec3(1.0, 0.72, 0.36) * on * (0.6 + 0.8 * cloudHash(floor(cell) + 7.0));
            }
            else
            {
                float lon = atan2(pe.y, pe.x);
                float lat = atan2(pe.z, length(pe.xy) * 0.99330562);
                vec2 uv = vec2(lon / (2.0 * PI) + 0.5, 0.5 - lat / PI);
                lights = texture2DLod(s_texNightLights, uv, 0.0).rgb;
            }
            color += lights * night * u_surfaceFx.z;
        }
    }

    // Tone mapping & gamma correction (or linear HDR for the post-processing chain).
    vec3 outColor = sceneOutput(color);
    outColor = mix(outColor, uiColor(u_clipEdgeColor.rgb), clipEdge * u_clipEdgeColor.a);
    if (underground > 0.5) {
        outColor = uiColor(u_undergroundColor.rgb);
    }
    gl_FragColor = vec4(outColor, alpha);
}
