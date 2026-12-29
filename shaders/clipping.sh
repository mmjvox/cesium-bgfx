// Clipping planes and polygons (fragment stage). Positions are relative to the eye.
#ifndef CLIPPING_SH
#define CLIPPING_SH

SAMPLER2D(s_clipMask, 10);
uniform vec4 u_clipPlanes[8];  // dot(xyz, p) + w = distance from the plane, > 0 kept
uniform vec4 u_clipParams;     // x plane count, y union (> 0.5), z edge width (m), w polygons: 0 off, 1 clip inside, 2 keep inside
uniform vec4 u_clipEdgeColor;  // rgb, a = opacity of the edge band
uniform vec4 u_clipMaskU;      // xyz = east / width,  w = offset: mask u = dot(xyz, p) + w
uniform vec4 u_clipMaskV;      // xyz = north / height, w = offset

// Discards the fragment if it is clipped. Returns how much of the edge colour
// to show (0..1) for a fragment kept next to a cut.
float clipFragment(vec3 p)
{
    float edge = 0.0;
    int count = int(u_clipParams.x + 0.5);
    if (count > 0)
    {
        bool unionRegions = u_clipParams.y > 0.5;
        float d = unionRegions ? 1.0e30 : -1.0e30;
        for (int i = 0; i < 8; ++i)
        {
            if (i >= count)
            {
                break;
            }
            float di = dot(u_clipPlanes[i].xyz, p) + u_clipPlanes[i].w;
            d = unionRegions ? min(d, di) : max(d, di);
        }
        if (d <= 0.0)
        {
            discard;
        }
        if (u_clipParams.z > 0.0)
        {
            edge = 1.0 - smoothstep(u_clipParams.z * 0.85, u_clipParams.z, d);
        }
    }
    if (u_clipParams.w > 0.5)
    {
        vec2 uv = vec2(dot(u_clipMaskU.xyz, p) + u_clipMaskU.w, dot(u_clipMaskV.xyz, p) + u_clipMaskV.w);
        bool inRect = uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0;
        float m = inRect ? texture2DLod(s_clipMask, uv, 0.0).r : 0.0;
        bool inside = m > 0.5;
        bool clipped = u_clipParams.w < 1.5 ? inside : !inside;
        if (clipped)
        {
            discard;
        }
    }
    return edge;
}

#endif
