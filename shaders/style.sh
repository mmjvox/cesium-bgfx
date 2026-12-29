// 3D Tiles styling lookup (vertex stage). Shared by vs_tile and vs_points.
//
// A style is evaluated on the CPU once per feature and uploaded as an RGBA32F
// texture (see StyleLookupLayout in Cesium3DTileStyle.h): cell c is two texels,
//   (r, g, b, a)             colour, a = 0 hides the feature
//   (pointSize, ., ., .)     point size in pixels (0 = default)
// Cell 0 is the "no feature" cell; a vertex's cell is its feature ID + 1.
#ifndef STYLE_SH
#define STYLE_SH

SAMPLER2D(s_styleLut, 14);
uniform vec4 u_styleParams; // x style active (> 0.5), y blend mode (0 highlight, 1 replace, 2 mix), z mix amount, w cell count

void fetchStyle(float cell, out vec4 styleColor, out float stylePointSize)
{
    styleColor     = vec4(1.0, 1.0, 1.0, 1.0);
    stylePointSize = 0.0;
    if (u_styleParams.x > 0.5)
    {
        int c = int(clamp(cell, 0.0, max(u_styleParams.w - 1.0, 0.0)));
        ivec2 texel = ivec2((c % 1024) * 2, c / 1024);
        styleColor     = texelFetch(s_styleLut, texel, 0);
        stylePointSize = texelFetch(s_styleLut, texel + ivec2(1, 0), 0).x;
    }
}

#endif
