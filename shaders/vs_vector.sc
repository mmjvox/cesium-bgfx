$input a_position, a_normal, a_texcoord0, a_color0, a_texcoord5, a_texcoord6
$output v_color0, v_texcoord0, v_vecExtra, v_worldPos

// Vector layer vertex shader: polygon fills, screen-space-width lines,
// billboards and SDF text, all relative to the eye (RTE).
//
//   kind 0 fill   : a_position = vertex
//   kind 1 line   : a_position = this end of a segment, a_normal = the other
//                   end, a_texcoord0 = (side -1/+1, distance along the line in m)
//   kind 2/3 sprite / text : a_position = anchor, a_normal.xy = corner offset
//                   in pixels (y up), a_texcoord0 = uv

#include <bgfx_shader.sh>
#include "scene_mode.sh"

// Second vertex stream (the same geometry on the flat map): a_texcoord5 = this
// vertex, a_texcoord6 = the other end of a line, each as map x, y relative to
// the chunk's origin (m) and height above the chunk origin's.
uniform vec4 u_mapOffset;  // xy: chunk origin on the map minus the camera's (m), z: its height (m)
uniform vec4 u_chunkUp;    // xyz: surface normal at the chunk origin (ECEF)

// Position relative to the eye after the scene mode: `local` is the vertex in
// the chunk's ECEF frame, `mapLocal` the same vertex on the map.
vec3 scenePosition(vec3 local, vec3 mapLocal)
{
    float height = mapLocal.z + u_mapOffset.z;
    vec3 globe   = mul(u_model[0], vec4(local, 1.0)).xyz;
    globe += u_chunkUp.xyz * ((u_sceneParams0.z - 1.0) * (height - u_sceneParams0.w));
    vec3 map = mapRelativeToEye(mapLocal.xy + u_mapOffset.xy, height);
    return blendScenePosition(globe, map);
}

uniform vec4 u_vecParams0; // x kind, y view-ray bias (m), z/w viewport size (px)
uniform vec4 u_vecParams1; // x line width px | sprite scale, y dash px, z glow, w near plane (m)
uniform vec4 u_vecParams2; // x focal length (px), y text outline (sdf units), z snap to pixel, w tight line caps
uniform vec4 u_vecTint;

void main()
{
    float kind     = u_vecParams0.x;
    float bias     = u_vecParams0.y;
    vec2 viewport  = u_vecParams0.zw;
    vec2 halfView  = viewport * 0.5;

    // Eye-relative position; pulling it towards the eye keeps draped geometry
    // from fighting with the surface it lies on.
    vec3 vp = mul(u_view, vec4(scenePosition(a_position, a_texcoord5.xyz), 1.0)).xyz;
    vp -= normalize(vp) * bias;

    vec4 outPos   = vec4(0.0, 0.0, 2.0, 1.0);
    vec4 extra    = vec4(0.0, 0.0, 0.0, 0.0);
    vec2 texcoord = a_texcoord0;

    if (kind < 0.5)
    {
        outPos = mul(u_proj, vec4(vp, 1.0));
    }
    else if (kind < 1.5)
    {
        vec3 vo = mul(u_view, vec4(scenePosition(a_normal, a_texcoord6.xyz), 1.0)).xyz;
        vo -= normalize(vo) * bias;

        float nearZ = -u_vecParams1.w;
        vec3 p = vp;
        vec3 o = vo;
        if (vp.z > nearZ && vo.z > nearZ)
        {
            // Entirely behind the camera.
            outPos = vec4(0.0, 0.0, 2.0, 1.0);
        }
        else
        {
            if (vp.z > nearZ) { p = vp + (vo - vp) * ((nearZ - vp.z) / (vo.z - vp.z)); }
            if (vo.z > nearZ) { o = vo + (vp - vo) * ((nearZ - vo.z) / (vp.z - vo.z)); }

            vec4 c0 = mul(u_proj, vec4(p, 1.0));
            vec4 c1 = mul(u_proj, vec4(o, 1.0));
            vec2 s0 = c0.xy / c0.w * halfView;
            vec2 s1 = c1.xy / c1.w * halfView;
            vec2 d  = s1 - s0;
            float len = length(d);
            vec2 dir  = len > 1e-4 ? d / len : vec2(1.0, 0.0);
            vec2 nrm  = vec2(-dir.y, dir.x);

            float halfW = u_vecParams1.x * 0.5;
            float glow  = u_vecParams1.z;
            float ext   = halfW * (1.0 + glow) + 1.0; // reach of the quad, incl. antialiasing

            // Caps reach as far as the glow, unless the line is a chain of many short
            // segments (a time-dynamic path): there overlapping caps would blend twice.
            float cap = u_vecParams2.w > 0.5 ? 1.5 : ext;
            vec2 offsetPx = nrm * (a_texcoord0.x * ext) - dir * cap;
            outPos = c0;
            outPos.xy += offsetPx / halfView * c0.w;

            float pxPerMeter = u_vecParams2.x / max(-vp.z, 1e-3);
            // Both ends of a segment must agree on which side of the line is "+":
            // each end turns its own screen direction by 90 degrees, so the end at
            // the other side of the segment sees the opposite normal. Pick the
            // sign from the direction, which the two ends see mirrored.
            float canonical = (dir.x > 1e-6 || (dir.x > -1e-6 && dir.y >= 0.0)) ? 1.0 : -1.0;
            texcoord = vec2(a_texcoord0.x * ext * canonical, a_texcoord0.y * pxPerMeter);
            extra    = vec4(ext, halfW, u_vecParams1.y, glow);
        }
    }
    else
    {
        vec4 c  = mul(u_proj, vec4(vp, 1.0));
        vec2 px = c.xy / c.w * halfView;
        if (u_vecParams2.z > 0.5)
        {
            px = floor(px + halfView + 0.5) - halfView; // whole pixels: crisp text
        }
        px += a_normal.xy * u_vecParams1.x;
        outPos = vec4(px / halfView * c.w, c.z, c.w);
    }

    v_worldPos = vec3_splat(0.0);
    if (kind < 0.5)
    {
        // Where the fill is on the globe, for receiving shadows.
        float h = a_texcoord5.z + u_mapOffset.z;
        v_worldPos = mul(u_model[0], vec4(a_position, 1.0)).xyz +
                     u_chunkUp.xyz * ((u_sceneParams0.z - 1.0) * (h - u_sceneParams0.w));
    }

    gl_Position  = outPos;
    v_color0     = a_color0 * u_vecTint;
    v_texcoord0  = texcoord;
    v_vecExtra   = extra;
}
