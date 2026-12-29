$input v_color0, v_texcoord0, v_vecExtra, v_worldPos

#include <bgfx_shader.sh>
#include "hdr.sh"
#include "shadow.sh"

SAMPLER2D(s_vecTex, 0);

uniform vec4 u_vecParams0;
uniform vec4 u_vecParams1;
uniform vec4 u_vecParams2;
uniform vec4 u_vecColor2; // text outline colour
uniform vec4 u_chunkUp;   // surface normal at the chunk (ECEF)

// Fabric materials (see Fabric.h): up to four layers composited in order.
//   u_fabricInfo: x layer count (0 = no material), y time (s)
//   layer k: u_fabric[4k] = (type, p0, p1, p2), [4k+1] colour A, [4k+2] colour B,
//            [4k+3] = (p3, p4, p5, p6)
// Types: 0 Color, 1 Image, 2 Checkerboard, 3 Stripe, 4 Grid, 5 PolylineGlow,
//        6 PolylineDash, 7 PolylineArrow, 8 Water
uniform vec4 u_fabricInfo;
uniform vec4 u_fabric[16];

// `st`: surface coordinates (0..1 over a polygon); for lines x = distance along
// in pixels, y = across the line in -1..1 (edge to edge). `isLine`: it is a line.
vec4 fabricLayer(int k, vec2 st, float alongPx, float across, bool isLine, vec4 tint)
{
    vec4 a = u_fabric[k * 4];
    vec4 colorA = u_fabric[k * 4 + 1];
    vec4 colorB = u_fabric[k * 4 + 2];
    vec4 b = u_fabric[k * 4 + 3];
    float type = a.x;
    if (isLine)
    {
        st = vec2(alongPx / 64.0, across * 0.5 + 0.5);
    }

    if (type < 0.5)
    {
        return colorA;
    }
    if (type < 1.5)
    {
        // Image: repeat (a.yz), tinted.
        return texture2D(s_vecTex, fract(st * a.yz)) * colorA;
    }
    if (type < 2.5)
    {
        // Checkerboard: repeat (a.yz).
        vec2 c = floor(st * a.yz);
        return mod(c.x + c.y, 2.0) < 0.5 ? colorA : colorB;
    }
    if (type < 3.5)
    {
        // Stripe: repeat a.y, offset a.z, orientation a.w (0 horizontal, 1 vertical).
        float pos = a.w > 0.5 ? st.x : st.y;
        float t = fract(pos * a.y + a.z);
        return t < 0.5 ? colorA : colorB;
    }
    if (type < 4.5)
    {
        // Grid: lineCount (a.yz), thickness a.w (fraction of a cell), cell alpha b.x.
        vec2 f = abs(fract(st * a.yz) - 0.5) * 2.0; // 1 at the cell border
        vec2 fw = max(fwidth(st * a.yz) * 2.0, vec2_splat(1e-4));
        vec2 m = smoothstep(vec2_splat(1.0) - vec2_splat(a.w) - fw, vec2_splat(1.0) - vec2_splat(a.w), f);
        float lineMask = max(m.x, m.y);
        return vec4(colorA.rgb, mix(b.x, colorA.a, lineMask));
    }
    if (type < 5.5)
    {
        // PolylineGlow: bright core, soft halo (power a.y).
        float d = abs(across);
        float core = 1.0 - smoothstep(0.0, 0.35 / max(a.y, 0.1), d);
        float halo = pow(max(1.0 - d, 0.0), 2.0 * max(a.y, 0.1)) * 0.65;
        return vec4(mix(colorA.rgb, vec3_splat(1.0), core * 0.45), colorA.a * max(core, halo));
    }
    if (type < 6.5)
    {
        // PolylineDash: dash length (px of one pattern repeat) a.y, 16-bit pattern a.z.
        float cell = floor(fract(alongPx / max(a.y, 1.0)) * 16.0);
        float on = mod(floor(a.z / exp2(cell)), 2.0);
        return on > 0.5 ? colorA : colorB;
    }
    if (type < 7.5)
    {
        // PolylineArrow: arrowheads repeating along the line, a.y px apart.
        float period = max(a.y, 8.0);
        float t = fract(alongPx / period);
        float shape = abs(across) * 0.9 + (1.0 - t) * 0.0;
        float head = step(abs(across) * 0.95, t * 1.15) * step(t, 0.55);
        float notch = step(abs(across) * 0.95, (t - 0.12) * 1.15);
        float arrow = clamp(head - notch * 0.8, 0.0, 1.0) * (1.0 - step(0.95, abs(across)));
        return vec4(colorA.rgb, colorA.a * (0.25 + 0.75 * arrow));
    }
    // Water: a.y frequency, a.z animation speed, a.w amplitude, b.x specular.
    float time = u_fabricInfo.y * a.z;
    vec2 p = st * a.y * 6.0;
    float w = sin(p.x + time) * 0.5 + sin(p.y * 1.3 - time * 1.1) * 0.5 + sin((p.x + p.y) * 0.7 + time * 0.6) * 0.5;
    float ripple = w * a.w;
    vec3 water = mix(colorA.rgb, colorB.rgb, 0.5 + 0.5 * ripple);
    float spec = pow(max(0.5 + 0.5 * w, 0.0), 8.0) * b.x;
    return vec4(water + vec3_splat(spec * 0.25), colorA.a);
}

vec4 fabricColor(vec2 st, float alongPx, float across, bool isLine, vec4 tint)
{
    vec4 result = fabricLayer(0, st, alongPx, across, isLine, tint);
    for (int k = 1; k < 4; ++k)
    {
        if (float(k) < u_fabricInfo.x)
        {
            vec4 layer = fabricLayer(k, st, alongPx, across, isLine, tint);
            float outA = layer.a + result.a * (1.0 - layer.a);
            vec3 rgb = (layer.rgb * layer.a + result.rgb * result.a * (1.0 - layer.a)) / max(outA, 1e-4);
            result = vec4(rgb, outA);
        }
    }
    return result;
}

void main()
{
    float kind  = u_vecParams0.x;
    vec4 color  = v_color0;

    if (kind < 0.5)
    {
        if (u_fabricInfo.x > 0.5)
        {
            vec4 f = fabricColor(v_texcoord0, 0.0, 0.0, false, color);
            color = vec4(f.rgb, f.a * color.a);
        }
        // Shadows on the ground fill.
        if (u_shadowParams.x > 0.5)
        {
            vec3 up = normalize(u_chunkUp.xyz);
            float cosL = dot(up, normalize(u_shadowSun.xyz));
            float lit = cosL > 0.0 ? shadowFactor(v_worldPos, up, cosL, gl_FragCoord.xy) : 1.0;
            color.rgb *= mix(0.5, 1.0, lit);
        }
        gl_FragColor = vec4(uiColor(color.rgb), color.a);
    }
    else if (kind < 1.5)
    {
        // x = distance from the centre line in pixels, y = distance along it in pixels.
        float dist  = abs(v_texcoord0.x);
        float halfW = v_vecExtra.y;
        float glow  = v_vecExtra.w;
        float dashPx = v_vecExtra.z;

        float core  = clamp(halfW - dist + 0.5, 0.0, 1.0);
        float alpha = core;
        if (u_fabricInfo.x > 0.5)
        {
            // A material draws the whole line: it also provides the glow and dashes.
            float reach = max(v_vecExtra.x, 1.0);
            float across = clamp(v_texcoord0.x / reach, -1.0, 1.0);
            vec4 f = fabricColor(vec2_splat(0.0), v_texcoord0.y, across, true, color);
            float edge = clamp(reach - abs(v_texcoord0.x) + 0.5, 0.0, 1.0);
            gl_FragColor = vec4(uiColor(f.rgb), f.a * color.a * edge);
            return;
        }
        if (glow > 0.0)
        {
            float t    = clamp((dist - halfW * 0.5) / max(v_vecExtra.x - halfW * 0.5, 1e-3), 0.0, 1.0);
            float halo = (1.0 - t) * (1.0 - t);
            alpha = max(core, halo * 0.55);
            color.rgb = mix(color.rgb, vec3(1.0, 1.0, 1.0), core * 0.45);
        }
        if (dashPx > 0.0)
        {
            float period = dashPx * 2.0;
            float fw     = max(fwidth(v_texcoord0.y), 1e-4);
            if (period > fw * 4.0)
            {
                float t  = fract(v_texcoord0.y / period);
                float aa = fw / period;
                float m  = smoothstep(0.0, aa, t) * (1.0 - smoothstep(0.5, 0.5 + aa, t));
                alpha *= m;
            }
        }
        gl_FragColor = vec4(uiColor(color.rgb), color.a * alpha);
    }
    else if (kind < 2.5)
    {
        vec4 t = texture2D(s_vecTex, v_texcoord0) * color;
        gl_FragColor = vec4(uiColor(t.rgb), t.a);
    }
    else
    {
        // Signed-distance-field text: 0.5 is the glyph edge.
        float d  = texture2D(s_vecTex, v_texcoord0).r;
        float w  = max(fwidth(d) * 0.75, 0.015);
        float outlineW = u_vecParams2.y;
        float fill  = smoothstep(0.502 - w, 0.502 + w, d);
        float outer = smoothstep(0.502 - outlineW - w, 0.502 - outlineW + w, d);
        vec3 rgb    = mix(u_vecColor2.rgb, color.rgb, fill);
        float a     = outer * mix(u_vecColor2.a, color.a, fill);
        gl_FragColor = vec4(uiColor(rgb), a);
    }
}
