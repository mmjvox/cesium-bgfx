$input v_worldPos, v_normal, v_tangent, v_texcoord0, v_overlayUv, v_color0, v_uvSet1

#include <bgfx_shader.sh>

SAMPLER2D(s_texColor, 0);
SAMPLER2D(s_texMetallicRoughness, 1);
SAMPLER2D(s_texNormal, 2);
SAMPLER2D(s_texEmissive, 3);
SAMPLER2D(s_texOverlay0, 4);
SAMPLER2D(s_texOverlay1, 5);
SAMPLER2D(s_texOcclusion, 6);

uniform vec4 u_baseColorFactor;
uniform vec4 u_pbrFactors;         // x = metallic, y = roughness, z = normalScale, w = normal map mode (0 = none, 1 = vertex tangents, 2 = screen-space derivative frame)
uniform vec4 u_emissiveFactor;     // xyz = emissive factor, w = unused
uniform vec4 u_materialFlags;      // x = alphaCutoff (<0 = no mask), y = unlit (>0.5), z = blend (>0.5)
uniform vec4 u_sunDirIntensity;    // xyz = world/ECEF-relative normalized sun dir, w = sun intensity
uniform vec4 u_sunColorAmbient;    // xyz = sun color, w = hemispheric ambient strength
uniform vec4 u_overlay0Transform;  // xy = translation, zw = scale
uniform vec4 u_overlay1Transform;  // xy = translation, zw = scale
uniform vec4 u_overlayFlags;       // x = overlay0 alpha (0=off), y = overlay1 alpha (0=off), z = camAltitude, w = fogDensity
uniform vec4 u_uvSets;            // which UV set (0 = TEXCOORD slot 0, 1 = slot 1) each texture uses: x base color, y metallic-roughness, z normal, w occlusion
uniform vec4 u_uvSets2;           // x = emissive UV set, y = occlusion strength, z = hasOcclusion (>0.5)
uniform vec4 u_cameraUp;           // xyz = camera/local up direction in ECEF, w = unused
// Globe translucency / underground (only for the globe's own tiles, not models).
uniform vec4 u_globeParams;        // x = front face alpha, y = back face alpha, z = camera is underground (>0.5), w = apply to this draw (>0.5)
uniform vec4 u_globeFade;          // distance fade of the globe's alpha: x near (m), y far (m), z alpha at near, w alpha at far
uniform vec4 u_undergroundColor;   // rgba seen on the underside of the globe from underground
uniform vec4 u_undergroundFade;    // distance fade of undergroundColor.a, as u_globeFade

const float PI = 3.14159265359;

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

vec3 fresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// Distance & altitude-scaled atmospheric horizon haze (aerial perspective)
vec3 applyHaze(vec3 color, float dist)
{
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
    float alpha = u_materialFlags.z > 0.5 ? baseColor.a : 1.0;
    float underground = 0.0;
    alpha *= globeAlpha(gl_FrontFacing, length(v_worldPos), underground);
    if (alpha < 0.003) {
        discard;
    }

    // Drape Raster Overlays (converted to linear)
    if (u_overlayFlags.x > 0.001) {
        vec2 uv0 = overlayTexCoord(v_overlayUv.xy, u_overlay0Transform);
        vec4 ov0 = texture2D(s_texOverlay0, uv0);
        float a0 = ov0.a * u_overlayFlags.x;
        baseColor.rgb = mix(baseColor.rgb, srgbToLinear(ov0.rgb), a0);
    }
    if (u_overlayFlags.y > 0.001) {
        vec2 uv1 = overlayTexCoord(v_overlayUv.zw, u_overlay1Transform);
        vec4 ov1 = texture2D(s_texOverlay1, uv1);
        float a1 = ov1.a * u_overlayFlags.y;
        baseColor.rgb = mix(baseColor.rgb, srgbToLinear(ov1.rgb), a1);
    }

    // KHR_materials_unlit (e.g. photogrammetry): lighting is already baked into
    // the texture, so only apply the aerial haze.
    if (u_materialFlags.y > 0.5) {
        vec3 unlitColor = linearToSrgb(applyHaze(baseColor.rgb, length(v_worldPos)));
        gl_FragColor = vec4(underground > 0.5 ? u_undergroundColor.rgb : unlitColor, alpha);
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

    vec3 F0 = mix(vec3_splat(0.04), baseColor.rgb, metallic);
    float NDF = distributionGGX(N, H, roughness);
    float G   = geometrySmith(N, V, L, roughness);
    vec3  F   = fresnelSchlick(max(dot(H, V), 0.0), F0);

    vec3 kS = F;
    vec3 kD = (vec3_splat(1.0) - kS) * (1.0 - metallic);

    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 0.0);
    vec3 specular = (NDF * G * F) / max(4.0 * NdotV * NdotL, 0.001);

    vec3 radiance = u_sunColorAmbient.rgb * u_sunDirIntensity.w;
    vec3 Lo = (kD * baseColor.rgb / PI + specular) * radiance * NdotL;

    // Hemispheric ambient / IBL approximation so shadowed sides remain readable
    vec3 upDir = normalize(u_cameraUp.xyz);
    float hemi = 0.5 + 0.5 * dot(N, upDir);
    vec3 skyAmb    = vec3(0.32, 0.44, 0.62);
    vec3 groundAmb = vec3(0.14, 0.13, 0.12);
    float occlusion = 1.0;
    if (u_uvSets2.z > 0.5) {
        occlusion = 1.0 + u_uvSets2.y * (texture2D(s_texOcclusion, uvOcc).r - 1.0);
    }
    vec3 ambient   = mix(groundAmb, skyAmb, hemi) * baseColor.rgb * u_sunColorAmbient.w * (1.0 - 0.5 * metallic) * occlusion;

    // Emissive
    vec3 emissive = srgbToLinear(texture2D(s_texEmissive, uvEmis).rgb) * u_emissiveFactor.rgb;

    vec3 color = ambient + Lo + emissive;

    color = applyHaze(color, length(v_worldPos));

    // Tone mapping & gamma correction
    color = linearToSrgb(acesToneMap(color));
    if (underground > 0.5) {
        color = u_undergroundColor.rgb;
    }
    gl_FragColor = vec4(color, alpha);
}
