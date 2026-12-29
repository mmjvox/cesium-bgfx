#pragma once

#include <cesium_bgfx/Export.h>

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace cesium_bgfx {

// Procedural surface materials for polygons and polylines, after CesiumJS's
// Fabric materials. A material is up to four layers, composited in order
// ("over"), each one a pattern:
//
//   Color           a constant colour
//   Image           an image file / data URI (as a billboard's), repeated
//   Checkerboard    two colours in a checker pattern
//   Stripe          alternating bands
//   Grid            lines over a translucent cell
//   PolylineGlow    a bright core with a soft halo (lines)
//   PolylineDash    a dash pattern along the line (lines)
//   PolylineArrow   arrowheads along the line (lines; CesiumJS draws one at the end)
//   Water           animated ripples (polygons)
//
// Polygon patterns use surface coordinates (s, t) running 0..1 over the bounding
// box of the polygon; line patterns run along the line in pixels. Colours are
// RGBA, not premultiplied, in [0, 1].
enum class FabricType {
    Color,
    Image,
    Checkerboard,
    Stripe,
    Grid,
    PolylineGlow,
    PolylineDash,
    PolylineArrow,
    Water,
};

struct CESIUM_BGFX_API FabricLayer {
    bool operator==(const FabricLayer&) const = default;

    FabricType type = FabricType::Color;
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};  // Color, Image tint, Checkerboard even, Stripe even, Grid lines, Dash, Glow, Arrow, Water base
    glm::vec4 color2{0.0f, 0.0f, 0.0f, 1.0f}; // Checkerboard odd, Stripe odd, Dash gap, Water highlights

    std::string image;                 // Image
    glm::vec2 repeat{1.0f, 1.0f};      // Image, Checkerboard, Stripe (x), cells (x: along s, y: along t)
    float offset = 0.0f;               // Stripe, 0..1 of a period
    bool vertical = false;             // Stripe: bands run along t (vary with s)
    glm::vec2 lineCount{8.0f, 8.0f};   // Grid
    float lineThickness = 0.06f;       // Grid, fraction of a cell
    float cellAlpha = 0.1f;            // Grid
    float glowPower = 0.25f;           // PolylineGlow
    float dashLength = 16.0f;          // PolylineDash: pixels of one repeat of the pattern
    uint16_t dashPattern = 255;        // PolylineDash: 16 bits, 1 = dash, from the start
    float arrowSpacing = 48.0f;        // PolylineArrow: pixels between arrowheads
    float frequency = 10.0f;           // Water
    float animationSpeed = 0.5f;       // Water
    float amplitude = 0.5f;            // Water
    float specularIntensity = 0.5f;    // Water

    static FabricLayer makeColor(const glm::vec4& color);
    static FabricLayer makeImage(std::string image, glm::vec2 repeat = {1.0f, 1.0f}, const glm::vec4& tint = {1, 1, 1, 1});
    static FabricLayer makeCheckerboard(const glm::vec4& even, const glm::vec4& odd, glm::vec2 repeat = {8.0f, 8.0f});
    static FabricLayer makeStripe(const glm::vec4& even, const glm::vec4& odd, float repeat = 5.0f, bool vertical = false,
                                  float offset = 0.0f);
    static FabricLayer makeGrid(const glm::vec4& color, glm::vec2 lineCount = {8.0f, 8.0f}, float lineThickness = 0.06f,
                                float cellAlpha = 0.1f);
    static FabricLayer makePolylineGlow(const glm::vec4& color, float glowPower = 0.25f);
    static FabricLayer makePolylineDash(const glm::vec4& color, const glm::vec4& gapColor = {0, 0, 0, 0},
                                        float dashLength = 16.0f, uint16_t pattern = 255);
    static FabricLayer makePolylineArrow(const glm::vec4& color, float spacing = 48.0f);
    static FabricLayer makeWater(const glm::vec4& base = {0.1f, 0.3f, 0.5f, 0.8f},
                                 const glm::vec4& highlights = {0.7f, 0.9f, 1.0f, 0.8f}, float frequency = 10.0f,
                                 float animationSpeed = 0.5f, float amplitude = 0.5f);
};

// The GPU form: what the vector fragment shader reads (see shaders/fs_vector.sc).
struct CESIUM_BGFX_API FabricPacked {
    uint32_t layerCount = 0;
    std::array<glm::vec4, 16> data{}; // four vec4 per layer
    // The first Image layer's image (the shader samples one image per material).
    std::string image;
};

class CESIUM_BGFX_API FabricMaterial {
public:
    static constexpr size_t kMaxLayers = 4;

    bool operator==(const FabricMaterial&) const = default;

    FabricMaterial() = default;
    explicit FabricMaterial(FabricLayer layer) { layers.push_back(std::move(layer)); }

    // Appends a layer on top. Layers beyond kMaxLayers are ignored.
    FabricMaterial& add(FabricLayer layer);

    // Single-layer shorthands.
    static FabricMaterial color(const glm::vec4& c) { return FabricMaterial(FabricLayer::makeColor(c)); }
    static FabricMaterial checkerboard(const glm::vec4& even, const glm::vec4& odd, glm::vec2 repeat = {8.0f, 8.0f}) {
        return FabricMaterial(FabricLayer::makeCheckerboard(even, odd, repeat));
    }
    static FabricMaterial stripe(const glm::vec4& even, const glm::vec4& odd, float repeat = 5.0f, bool vertical = false) {
        return FabricMaterial(FabricLayer::makeStripe(even, odd, repeat, vertical));
    }
    static FabricMaterial grid(const glm::vec4& color, glm::vec2 lineCount = {8.0f, 8.0f}) {
        return FabricMaterial(FabricLayer::makeGrid(color, lineCount));
    }
    static FabricMaterial image(std::string path, glm::vec2 repeat = {1.0f, 1.0f}) {
        return FabricMaterial(FabricLayer::makeImage(std::move(path), repeat));
    }
    static FabricMaterial polylineGlow(const glm::vec4& color, float power = 0.25f) {
        return FabricMaterial(FabricLayer::makePolylineGlow(color, power));
    }
    static FabricMaterial polylineDash(const glm::vec4& color, const glm::vec4& gap = {0, 0, 0, 0}, float length = 16.0f,
                                       uint16_t pattern = 255) {
        return FabricMaterial(FabricLayer::makePolylineDash(color, gap, length, pattern));
    }
    static FabricMaterial polylineArrow(const glm::vec4& color, float spacing = 48.0f) {
        return FabricMaterial(FabricLayer::makePolylineArrow(color, spacing));
    }
    static FabricMaterial water() { return FabricMaterial(FabricLayer::makeWater()); }

    bool empty() const noexcept { return layers.empty(); }
    FabricPacked pack() const;

    std::vector<FabricLayer> layers;
};

} // namespace cesium_bgfx
