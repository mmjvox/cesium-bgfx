$input v_texcoord0

#include <bgfx_shader.sh>
#include "post.sh"

// Edge detection: Sobel on luminance plus depth discontinuities (s_ppAux).
// u_ppUser[0]: x strength, y threshold, z mix with the scene (0 = edges only);
// u_ppUser[1].rgb edge colour
void main()
{
    vec2 uv = v_texcoord0;
    vec2 t = u_ppTexel.xy;
    float tl = ppLuma(texture2D(s_ppColor, uv + vec2(-t.x, -t.y)).rgb);
    float tc = ppLuma(texture2D(s_ppColor, uv + vec2( 0.0, -t.y)).rgb);
    float tr = ppLuma(texture2D(s_ppColor, uv + vec2( t.x, -t.y)).rgb);
    float ml = ppLuma(texture2D(s_ppColor, uv + vec2(-t.x,  0.0)).rgb);
    float mr = ppLuma(texture2D(s_ppColor, uv + vec2( t.x,  0.0)).rgb);
    float bl = ppLuma(texture2D(s_ppColor, uv + vec2(-t.x,  t.y)).rgb);
    float bc = ppLuma(texture2D(s_ppColor, uv + vec2( 0.0,  t.y)).rgb);
    float br = ppLuma(texture2D(s_ppColor, uv + vec2( t.x,  t.y)).rgb);
    float gx = (tr + 2.0 * mr + br) - (tl + 2.0 * ml + bl);
    float gy = (bl + 2.0 * bc + br) - (tl + 2.0 * tc + tr);
    float edge = length(vec2(gx, gy));

    float d0 = texture2DLod(s_ppAux, uv, 0.0).x;
    float dx = texture2DLod(s_ppAux, uv + vec2(t.x, 0.0), 0.0).x;
    float dy = texture2DLod(s_ppAux, uv + vec2(0.0, t.y), 0.0).x;
    float depthEdge = (abs(dx - d0) + abs(dy - d0)) / max(d0, 1.0) * 60.0;
    edge = max(edge, min(depthEdge, 1.0));

    float strength = u_ppUser[0].x > 0.0 ? u_ppUser[0].x : 1.0;
    float m = smoothstep(u_ppUser[0].y, u_ppUser[0].y + 0.15, edge * strength);
    vec3 scene = texture2D(s_ppColor, uv).rgb * u_ppUser[0].z;
    vec3 colour = dot(u_ppUser[1].rgb, vec3_splat(1.0)) > 0.0 ? u_ppUser[1].rgb : vec3(0.0, 0.0, 0.0);
    gl_FragColor = vec4(mix(scene, colour, m), 1.0);
}
