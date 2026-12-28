$input v_color0, v_texcoord0, v_vecExtra

#include <bgfx_shader.sh>

SAMPLER2D(s_vecTex, 0);

uniform vec4 u_vecParams0;
uniform vec4 u_vecParams1;
uniform vec4 u_vecParams2;
uniform vec4 u_vecColor2; // text outline colour

void main()
{
    float kind  = u_vecParams0.x;
    vec4 color  = v_color0;

    if (kind < 0.5)
    {
        gl_FragColor = color;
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
        gl_FragColor = vec4(color.rgb, color.a * alpha);
    }
    else if (kind < 2.5)
    {
        gl_FragColor = texture2D(s_vecTex, v_texcoord0) * color;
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
        gl_FragColor = vec4(rgb, a);
    }
}
