// Texture coordinates use centroid interpolation: with MSAA, pixel-centre
// interpolation on edge pixels lands outside the triangle and samples the
// neighbouring chart of the texture atlas, drawing seams along every edge.
vec3 v_worldPos  : TEXCOORD3 = vec3(0.0, 0.0, 0.0);
vec3 v_normal    : NORMAL    = vec3(0.0, 0.0, 1.0);
vec4 v_tangent   : TANGENT   = vec4(1.0, 0.0, 0.0, 1.0);
centroid vec2 v_texcoord0 : TEXCOORD0 = vec2(0.0, 0.0);
centroid vec4 v_overlayUv : TEXCOORD1 = vec4(0.0, 0.0, 0.0, 0.0);
centroid vec2 v_uvSet1    : TEXCOORD2 = vec2(0.0, 0.0);
vec4 v_color0    : COLOR0    = vec4(1.0, 1.0, 1.0, 1.0);
vec4 v_styleColor : COLOR1   = vec4(1.0, 1.0, 1.0, 1.0);
centroid vec4 v_overlayUv2 : TEXCOORD4 = vec4(0.0, 0.0, 0.0, 0.0);
vec4 v_pointExtra : TEXCOORD7 = vec4(0.0, 0.0, 0.0, 0.0);

vec3 a_position  : POSITION;
vec3 a_normal    : NORMAL;
vec4 a_tangent   : TANGENT;
vec2 a_texcoord0 : TEXCOORD0;
vec2 a_texcoord1 : TEXCOORD1;
vec2 a_texcoord2 : TEXCOORD2;
vec4 a_color0    : COLOR0;
vec2 a_texcoord3 : TEXCOORD3;
vec4 v_vecExtra  : TEXCOORD4 = vec4(0.0, 0.0, 0.0, 0.0);
vec3 a_texcoord5 : TEXCOORD5;
vec4 a_texcoord6 : TEXCOORD6;
vec4 a_texcoord4 : TEXCOORD4;
float a_texcoord7 : TEXCOORD7;
