$input v_texcoord0

// The split-screen divider: a thin vertical line with a round handle.
#include <bgfx_shader.sh>

uniform vec4 u_dividerParams; // x position (px from the left), y half width (px), z handle radius (px), w view height (px)

void main()
{
    float dx = abs(gl_FragCoord.x - u_dividerParams.x);
    float bar = 1.0 - smoothstep(u_dividerParams.y - 1.0, u_dividerParams.y, dx);

    // Handle: a disc halfway down.
    vec2 centre = vec2(u_dividerParams.x, u_dividerParams.w * 0.5);
    float dist = length(gl_FragCoord.xy - centre);
    float disc = 1.0 - smoothstep(u_dividerParams.z - 1.0, u_dividerParams.z, dist);
    float ring = smoothstep(u_dividerParams.z - 3.0, u_dividerParams.z - 2.0, dist);

    vec3 color = mix(vec3(1.0, 1.0, 1.0), vec3(0.15, 0.17, 0.2), disc * (1.0 - ring) * 0.85);
    float alpha = max(bar * 0.9, disc);
    if (alpha < 0.01)
    {
        discard;
    }
    gl_FragColor = vec4(color, alpha);
}
