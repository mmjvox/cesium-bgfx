#pragma once

// Signed-distance-field glyph atlas for labels. Glyphs come from a TrueType
// font (stb_truetype) when one can be found, else from bgfx's built-in 8x16
// bitmap font (ASCII only). Pure CPU: the renderer uploads `pixels()`.

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cesium_bgfx {

class FontAtlas {
public:
    struct Glyph {
        glm::vec4 uv{0.0f};      // u0, v0, u1, v1 (v0 = top)
        glm::vec2 offset{0.0f};  // top-left corner from the pen, at baseline, y down, in atlas pixels
        glm::vec2 size{0.0f};    // quad size in atlas pixels (includes the SDF padding)
        float advance = 0.0f;    // atlas pixels
    };

    // A laid-out text: quads in pixels relative to the anchor (y up).
    struct Quad {
        glm::vec2 min; // left, bottom
        glm::vec2 max; // right, top
        glm::vec4 uv;  // u0, v0, u1, v1; v0 belongs to the top edge
    };
    struct Layout {
        std::vector<Quad> quads;
        glm::vec4 rect{0.0f}; // left, bottom, right, top of the text block
    };

    // `fontPath` empty or unreadable: search the system, then fall back to the
    // built-in bitmap font. Returns false only if nothing could be built.
    bool build(const std::string& fontPath);

    uint32_t width() const noexcept { return _width; }
    uint32_t height() const noexcept { return _height; }
    const std::vector<uint8_t>& pixels() const noexcept { return _pixels; }
    float emPixels() const noexcept { return _em; }
    bool usesTrueType() const noexcept { return _trueType; }

    // Lays out UTF-8 `text` (with '\n') at `fontSizePixels`, aligned to the
    // anchor. Unknown characters become '?'.
    Layout layout(
        std::string_view text,
        float fontSizePixels,
        int horizontal, // 0 left, 1 centre, 2 right
        int vertical,   // 0 top, 1 centre, 2 bottom, 3 baseline
        glm::vec2 pixelOffset) const;

    // Pixel width of the widest line (no alignment).
    float measure(std::string_view text, float fontSizePixels) const;

private:
    const Glyph* find(uint32_t codepoint) const;

    uint32_t _width = 0, _height = 0;
    std::vector<uint8_t> _pixels;
    std::unordered_map<uint32_t, Glyph> _glyphs;
    float _em       = 32.0f;
    float _ascent   = 26.0f;
    float _descent  = 6.0f; // positive
    float _lineGap  = 0.0f;
    bool _trueType  = false;
};

} // namespace cesium_bgfx
