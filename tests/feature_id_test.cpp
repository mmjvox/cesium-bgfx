// Feature IDs for picking: barycentric weights and feature ID textures. No GPU.
#include <cesium_bgfx/BgfxPrepareRendererResources.h>
#include <cesium_bgfx/TilePicker.h>

#include <cmath>
#include <cstdio>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool near(const glm::dvec3& a, const glm::dvec3& b) {
    return glm::length(a - b) < 1e-9;
}

} // namespace

int main() {
    // Barycentric weights.
    const glm::dvec3 a(0, 0, 0), b(4, 0, 0), c(0, 4, 0);
    check(near(TilePicker::barycentric(a, a, b, c), {1, 0, 0}), "barycentric at a");
    check(near(TilePicker::barycentric(b, a, b, c), {0, 1, 0}), "barycentric at b");
    check(near(TilePicker::barycentric(c, a, b, c), {0, 0, 1}), "barycentric at c");
    check(near(TilePicker::barycentric({1, 1, 0}, a, b, c), {0.5, 0.25, 0.25}), "barycentric inside");
    check(near(TilePicker::barycentric({1, 1, 0}, a, a, a), {1, 0, 0}), "degenerate triangle");

    // A 2x2 feature ID texture (top row 10, 11; bottom row 12, 13), one channel.
    FeatureIdTextureData tex;
    tex.width = 2;
    tex.height = 2;
    tex.channelCount = 1;
    tex.texels = {10, 11, 12, 13};
    check(tex.valid(), "texture is valid");
    check(tex.sample({0.25f, 0.25f}) == 10, "top-left texel");
    check(tex.sample({0.75f, 0.25f}) == 11, "top-right texel");
    check(tex.sample({0.25f, 0.75f}) == 12, "bottom-left texel");
    check(tex.sample({0.75f, 0.75f}) == 13, "bottom-right texel");
    check(tex.sample({1.25f, 0.25f}) == 10, "repeat wraps u");
    tex.wrapS = FeatureIdTextureData::Wrap::ClampToEdge;
    check(tex.sample({1.25f, 0.25f}) == 11, "clamp holds the last texel");
    tex.wrapS = FeatureIdTextureData::Wrap::MirroredRepeat;
    check(tex.sample({1.25f, 0.25f}) == 11, "mirror reflects u");
    tex.wrapS = FeatureIdTextureData::Wrap::Repeat;
    check(tex.sample({1.0f, 1.0f}) == 10, "u = v = 1 wraps to the first texel");
    tex.nullFeatureId = 12;
    check(tex.sample({0.25f, 0.75f}) == -1, "null feature ID reads as no feature");
    tex.nullFeatureId = -1;

    // Multiple channels form a little-endian integer.
    FeatureIdTextureData wide;
    wide.width = 1;
    wide.height = 1;
    wide.channelCount = 2;
    wide.texels = {0x34, 0x12};
    check(wide.sample({0.5f, 0.5f}) == 0x1234, "two channels combine little-endian");

    // Lookup through a triangle: its vertices sit in the four texture quadrants.
    PickingPrimitiveData picking;
    picking.featureIdTexture = tex;
    picking.featureIdTexture.uvs = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}};
    check(TilePicker::featureIdAt(picking, 0, 1, 2, {1, 0, 0}) == 10, "texture ID at vertex 0");
    check(TilePicker::featureIdAt(picking, 0, 1, 2, {0, 1, 0}) == 11, "texture ID at vertex 1");
    check(TilePicker::featureIdAt(picking, 0, 1, 2, {0, 0, 1}) == 12, "texture ID at vertex 2");
    // Centre of the triangle interpolates to uv (0.4167, 0.4167): still the top-left texel.
    check(TilePicker::featureIdAt(picking, 0, 1, 2, {1.0 / 3, 1.0 / 3, 1.0 / 3}) == 10, "texture ID at centroid");
    // Between vertices 1 and 2 the interpolated uv is (0.5, 0.5), which is the bottom-right texel.
    check(TilePicker::featureIdAt(picking, 0, 1, 2, {0.0, 0.5, 0.5}) == 13, "texture ID on the far edge");
    check(TilePicker::featureIdAt(picking, 0, 1, 7, {1, 0, 0}) == -1, "out-of-range index gives no feature");

    // Vertex attribute IDs take precedence and use the first vertex.
    picking.featureIds = {5, 6, 7};
    check(TilePicker::featureIdAt(picking, 1, 2, 0, {0.2, 0.3, 0.5}) == 6, "attribute ID at first vertex");
    PickingPrimitiveData none;
    check(TilePicker::featureIdAt(none, 0, 1, 2, {1, 0, 0}) == -1, "no feature IDs");

    if (failures == 0) {
        std::printf("feature ID tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
