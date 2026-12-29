#ifndef POST_SH
#define POST_SH

// Inputs of a post-processing pass (see PostProcess.cpp).
SAMPLER2D(s_ppColor, 0);  // the previous pass's colour
SAMPLER2D(s_ppAux, 1);    // depth (eye distance, 0 = nothing), AO or bloom: per pass
SAMPLER2D(s_ppAux2, 2);

uniform vec4 u_ppTexel;   // xy: texel size of s_ppColor, zw: texel size of the target
uniform vec4 u_ppA;       // pass parameters
uniform vec4 u_ppB;
uniform vec4 u_ppFlipV;   // x: 1 when texture coordinates start at the top
uniform vec4 u_ppUser[4]; // custom stage parameters
uniform vec4 u_ppTime;    // x seconds, y width, z height (px), w frame

float ppLuma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

#endif
