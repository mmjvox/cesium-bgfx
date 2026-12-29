#ifndef HDR_SH
#define HDR_SH

// Output stage shared by every shader that writes final scene colour.
//   x: 1 = the target is the HDR post-processing buffer: write linear light, the
//      post chain tone-maps and applies gamma. 0 = write display colour directly.
//   y: tone mapper id, z: exposure, w: display gamma (see tonemap.sh)
uniform vec4 u_hdrParams;

#include "tonemap.sh"

// A colour authored in display (sRGB-like) space, e.g. a vector line or a label.
// In HDR mode it is inverse tone-mapped so the post chain restores it.
vec3 uiColor(vec3 display)
{
    if (u_hdrParams.x < 0.5)
    {
        return display;
    }
    return inverseToneMapFromDisplay(display, u_hdrParams.y, u_hdrParams.w) / max(u_hdrParams.z, 1e-3);
}

// Final colour of lit scene geometry given in linear light: written as is in HDR
// mode, else exposed, tone-mapped and gamma-encoded here (the same curve the post
// chain applies, so the two paths look alike).
vec3 sceneOutput(vec3 linearColor)
{
    if (u_hdrParams.x > 0.5)
    {
        return min(linearColor, vec3_splat(4000.0));
    }
    return toneMapToDisplay(linearColor * u_hdrParams.z, u_hdrParams.y, u_hdrParams.w);
}

#endif
