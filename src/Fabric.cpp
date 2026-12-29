#include <cesium_bgfx/Fabric.h>

#include <algorithm>

namespace cesium_bgfx {

FabricLayer FabricLayer::makeColor(const glm::vec4& color) {
    FabricLayer l;
    l.type = FabricType::Color;
    l.color = color;
    return l;
}

FabricLayer FabricLayer::makeImage(std::string image, glm::vec2 repeat, const glm::vec4& tint) {
    FabricLayer l;
    l.type = FabricType::Image;
    l.image = std::move(image);
    l.repeat = repeat;
    l.color = tint;
    return l;
}

FabricLayer FabricLayer::makeCheckerboard(const glm::vec4& even, const glm::vec4& odd, glm::vec2 repeat) {
    FabricLayer l;
    l.type = FabricType::Checkerboard;
    l.color = even;
    l.color2 = odd;
    l.repeat = repeat;
    return l;
}

FabricLayer FabricLayer::makeStripe(const glm::vec4& even, const glm::vec4& odd, float repeat, bool vertical,
                                    float offset) {
    FabricLayer l;
    l.type = FabricType::Stripe;
    l.color = even;
    l.color2 = odd;
    l.repeat = glm::vec2(repeat, repeat);
    l.vertical = vertical;
    l.offset = offset;
    return l;
}

FabricLayer FabricLayer::makeGrid(const glm::vec4& color, glm::vec2 lineCount, float lineThickness, float cellAlpha) {
    FabricLayer l;
    l.type = FabricType::Grid;
    l.color = color;
    l.lineCount = lineCount;
    l.lineThickness = lineThickness;
    l.cellAlpha = cellAlpha;
    return l;
}

FabricLayer FabricLayer::makePolylineGlow(const glm::vec4& color, float glowPower) {
    FabricLayer l;
    l.type = FabricType::PolylineGlow;
    l.color = color;
    l.glowPower = glowPower;
    return l;
}

FabricLayer FabricLayer::makePolylineDash(const glm::vec4& color, const glm::vec4& gapColor, float dashLength,
                                          uint16_t pattern) {
    FabricLayer l;
    l.type = FabricType::PolylineDash;
    l.color = color;
    l.color2 = gapColor;
    l.dashLength = dashLength;
    l.dashPattern = pattern;
    return l;
}

FabricLayer FabricLayer::makePolylineArrow(const glm::vec4& color, float spacing) {
    FabricLayer l;
    l.type = FabricType::PolylineArrow;
    l.color = color;
    l.arrowSpacing = spacing;
    return l;
}

FabricLayer FabricLayer::makeWater(const glm::vec4& base, const glm::vec4& highlights, float frequency,
                                   float animationSpeed, float amplitude) {
    FabricLayer l;
    l.type = FabricType::Water;
    l.color = base;
    l.color2 = highlights;
    l.frequency = frequency;
    l.animationSpeed = animationSpeed;
    l.amplitude = amplitude;
    return l;
}

FabricMaterial& FabricMaterial::add(FabricLayer layer) {
    if (layers.size() < kMaxLayers) {
        layers.push_back(std::move(layer));
    }
    return *this;
}

FabricPacked FabricMaterial::pack() const {
    FabricPacked out;
    out.layerCount = static_cast<uint32_t>(std::min(layers.size(), kMaxLayers));
    for (uint32_t k = 0; k < out.layerCount; ++k) {
        const FabricLayer& l = layers[k];
        glm::vec4& head = out.data[k * 4];
        glm::vec4& extra = out.data[k * 4 + 3];
        out.data[k * 4 + 1] = l.color;
        out.data[k * 4 + 2] = l.color2;
        head = glm::vec4(static_cast<float>(l.type), 0.0f, 0.0f, 0.0f);
        extra = glm::vec4(0.0f);
        switch (l.type) {
            case FabricType::Color:
                break;
            case FabricType::Image:
                head = glm::vec4(static_cast<float>(l.type), l.repeat.x, l.repeat.y, 0.0f);
                if (out.image.empty()) {
                    out.image = l.image;
                }
                break;
            case FabricType::Checkerboard:
                head = glm::vec4(static_cast<float>(l.type), l.repeat.x, l.repeat.y, 0.0f);
                break;
            case FabricType::Stripe:
                head = glm::vec4(static_cast<float>(l.type), l.repeat.x, l.offset, l.vertical ? 1.0f : 0.0f);
                break;
            case FabricType::Grid:
                head = glm::vec4(static_cast<float>(l.type), l.lineCount.x, l.lineCount.y,
                                 std::clamp(l.lineThickness, 0.0f, 1.0f));
                extra.x = l.cellAlpha;
                break;
            case FabricType::PolylineGlow:
                head.y = l.glowPower;
                break;
            case FabricType::PolylineDash:
                head.y = l.dashLength;
                head.z = static_cast<float>(l.dashPattern);
                break;
            case FabricType::PolylineArrow:
                head.y = l.arrowSpacing;
                break;
            case FabricType::Water:
                head = glm::vec4(static_cast<float>(l.type), l.frequency, l.animationSpeed, l.amplitude);
                extra.x = l.specularIntensity;
                break;
        }
    }
    return out;
}

} // namespace cesium_bgfx
