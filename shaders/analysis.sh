#ifndef ANALYSIS_SH
#define ANALYSIS_SH

// Spatial analysis drawn on the surface (see AnalysisRenderer.cpp): terrain
// shading modes (elevation / slope / aspect ramps, contour lines) and the
// viewshed (visible and occluded parts of the surface seen from an observer).

SAMPLER2D(s_viewshed, 13);

uniform vec4 u_anMode;       // x mode (0 none, 1 elevation, 2 slope, 3 aspect), y opacity, z contour interval (m, 0 = off), w index contour every n
uniform vec4 u_anMisc;       // x ramp stop count, y contour width (px), z camera height above the ellipsoid (m), w local planet radius (m)
uniform vec4 u_anEye;        // xyz eye position in ECEF (m)
uniform vec4 u_anContour;    // rgb contour colour (sRGB), a 1 = analysis applies to this draw
uniform vec4 u_anRamp[8];    // rgb colour (sRGB), w value (m or degrees)

uniform vec4 u_vsParams;     // x on, y max distance (m), z 1 if v is flipped (origin top), w opacity
uniform vec4 u_vsObs;        // xyz observer relative to the eye, w bias fraction
uniform vec4 u_vsBias;       // x bias (m), y horizontal half FOV (rad), z vertical half FOV (rad), w 1 / resolution
uniform vec4 u_vsAxes[3];    // looking direction, right and up of the observer (ECEF)
uniform vec4 u_vsVisible;    // rgb sRGB
uniform vec4 u_vsOccluded;

vec3 anLinear(vec3 c)
{
    return pow(max(c, vec3_splat(0.0)), vec3_splat(2.2));
}

vec3 anRamp(float value)
{
    int count = int(u_anMisc.x + 0.5);
    vec3 color = u_anRamp[0].rgb;
    for (int i = 1; i < 8; ++i)
    {
        if (i < count)
        {
            float a = u_anRamp[i - 1].w;
            float b = u_anRamp[i].w;
            float t = clamp((value - a) / max(b - a, 1e-4), 0.0, 1.0);
            color = value > a ? mix(u_anRamp[i - 1].rgb, u_anRamp[i].rgb, t) : color;
        }
    }
    return color;
}

vec3 anHue(float turn)
{
    vec3 k = abs(fract(vec3(turn, turn + 2.0 / 3.0, turn + 1.0 / 3.0)) * 6.0 - 3.0) - 1.0;
    return clamp(k, 0.0, 1.0);
}

// Viewshed: x = 1 inside the analysed volume, y = 1 if the surface point is visible.
vec2 viewshedAt(vec3 pos, vec3 n)
{
    vec3 d = pos - u_vsObs.xyz;
    float dist = length(d);
    if (dist > u_vsParams.y || dist < 0.01)
    {
        return vec2(0.0, 0.0);
    }
    vec3 dir = d / dist;
    float ex = dot(dir, u_vsAxes[1].xyz);
    float ey = dot(dir, u_vsAxes[2].xyz);
    float ez = dot(dir, u_vsAxes[0].xyz);
    if (u_vsBias.y < 3.0)
    {
        if (abs(atan2(ex, ez)) > u_vsBias.y)
        {
            return vec2(0.0, 0.0);
        }
    }
    if (u_vsBias.z < 1.5)
    {
        if (abs(asin(clamp(ey, -1.0, 1.0))) > u_vsBias.z)
        {
            return vec2(0.0, 0.0);
        }
    }
    // The cube face along the major axis of d (faces: +x -x +y -y +z -z in ECEF).
    vec3 a = abs(d);
    float face;
    vec3 r;
    vec3 u;
    vec3 f;
    if (a.x >= a.y && a.x >= a.z)
    {
        bool pos = d.x > 0.0;
        face = pos ? 0.0 : 1.0;
        f = vec3(pos ? 1.0 : -1.0, 0.0, 0.0);
        r = vec3(0.0, pos ? 1.0 : -1.0, 0.0);
        u = vec3(0.0, 0.0, 1.0);
    }
    else if (a.y >= a.z)
    {
        bool pos = d.y > 0.0;
        face = pos ? 2.0 : 3.0;
        f = vec3(0.0, pos ? 1.0 : -1.0, 0.0);
        r = vec3(pos ? -1.0 : 1.0, 0.0, 0.0);
        u = vec3(0.0, 0.0, 1.0);
    }
    else
    {
        bool pos = d.z > 0.0;
        face = pos ? 4.0 : 5.0;
        f = vec3(0.0, 0.0, pos ? 1.0 : -1.0);
        r = vec3(1.0, 0.0, 0.0);
        u = vec3(0.0, pos ? 1.0 : -1.0, 0.0);
    }
    float w = dot(f, d);
    vec2 st = vec2(dot(r, d), dot(u, d)) / max(w, 1e-4) * 0.5 + 0.5;
    st = clamp(st, vec2_splat(0.0), vec2_splat(1.0));
    float v = u_vsParams.z > 0.5 ? 1.0 - st.y : st.y;
    float stored = texture2DLod(s_viewshed, vec2((face + st.x) / 6.0, v), 0.0).x;
    // Depth bias: constant, proportional to the distance, and scaled by the slope seen from the
    // observer (a grazing surface spans a large depth range within one texel of the cube).
    float facing = -dot(n, dir);
    if (facing <= 0.0)
    {
        return vec2(1.0, 0.0); // faces away from the observer
    }
    float tanTheta = min(sqrt(max(1.0 - facing * facing, 0.0)) / facing, 40.0);
    float texel = dist * 2.5 * u_vsBias.w;
    float bias = (u_vsObs.w * dist + u_vsBias.x + texel * (1.0 + tanTheta)) / u_vsParams.y;
    return vec2(1.0, (dist / u_vsParams.y) <= stored + bias ? 1.0 : 0.0);
}

// `color` is linear; pos is relative to the eye; dPosDx / dPosDy are its screen-space derivatives.
vec3 applyAnalysis(vec3 color, vec3 pos, vec3 dPosDx, vec3 dPosDy)
{
    vec3 n = normalize(cross(dPosDx, dPosDy));
    if (dot(n, pos) > 0.0) // face the camera
    {
        n = -n;
    }
    if (u_anContour.a > 0.5)
    {
        vec3 pe = u_anEye.xyz + pos;
        vec3 up = normalize(pe);
        // Height above the ellipsoid: the camera's plus the offset along its local up, less the curvature.
        vec3 camUp = normalize(u_anEye.xyz);
        float along = dot(pos, camUp);
        float height = u_anMisc.z + along - (dot(pos, pos) - along * along) / (2.0 * u_anMisc.w);

        float mode = u_anMode.x;
        if (mode > 0.5)
        {
            vec3 ramp = vec3_splat(0.5);
            if (mode < 1.5)
            {
                ramp = anRamp(height);
            }
            else if (mode < 2.5)
            {
                float slope = degrees(acos(clamp(dot(n, up), -1.0, 1.0)));
                ramp = anRamp(slope);
            }
            else
            {
                vec3 east = normalize(cross(vec3(0.0, 0.0, 1.0), up));
                vec3 north = cross(up, east);
                vec3 h = n - up * dot(n, up);
                float len = length(h);
                float aspect = atan2(dot(h, east), dot(h, north)); // compass bearing the slope faces, radians from north
                ramp = len < 0.02 ? vec3_splat(0.6) : anHue(aspect / 6.2831853 + 0.5);
            }
            color = mix(color, anLinear(ramp), u_anMode.y);
        }
        if (u_anMode.z > 0.0)
        {
            float t = height / u_anMode.z;
            float distCells = abs(fract(t - 0.5) - 0.5);
            float cell = floor(t + 0.5);
            bool isIndex = u_anMode.w > 1.5 && mod(cell, u_anMode.w) < 0.5;
            float w = max(fwidth(t), 1e-6);
            float px = u_anMisc.y * (isIndex ? 2.0 : 1.0) * 0.5;
            float contourLine = 1.0 - smoothstep(px * w * 0.5, px * w * 1.5 + 1e-6, distCells);
            color = mix(color, anLinear(u_anContour.rgb), contourLine);
        }
    }
    if (u_vsParams.x > 0.5)
    {
        vec2 vs = viewshedAt(pos, n);
        if (vs.x > 0.5)
        {
            vec3 tint = anLinear(vs.y > 0.5 ? u_vsVisible.rgb : u_vsOccluded.rgb);
            color = mix(color, tint, u_vsParams.w);
        }
    }
    return color;
}

#endif
