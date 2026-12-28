#include "FontAtlas.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb_truetype.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <charset.h> // bgfx: vga8x16

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace cesium_bgfx {

namespace {

constexpr int kPad          = 6;   // SDF padding in atlas pixels
constexpr float kEmPixels   = 32.0f;
constexpr int kAtlasWidth   = 1024;

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string findSystemFont() {
    static const char* kCandidates[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
        "/Library/Fonts/Arial.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
    };
    for (const char* path : kCandidates) {
        std::ifstream in(path, std::ios::binary);
        if (in) {
            return path;
        }
    }
    return {};
}

// Shelf packer.
struct Packer {
    int x = 1, y = 1, rowHeight = 0;
    bool place(int w, int h, int& outX, int& outY) {
        if (x + w + 1 > kAtlasWidth) {
            x = 1;
            y += rowHeight + 1;
            rowHeight = 0;
        }
        outX      = x;
        outY      = y;
        x        += w + 1;
        rowHeight = std::max(rowHeight, h);
        return true;
    }
    int usedHeight() const { return y + rowHeight + 1; }
};

uint32_t nextPow2(uint32_t v) {
    uint32_t p = 1;
    while (p < v) {
        p <<= 1;
    }
    return p;
}

// Next code point of a UTF-8 string.
uint32_t nextCodepoint(std::string_view s, size_t& i) {
    const unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80) {
        return c;
    }
    int extra = c >= 0xF0 ? 3 : (c >= 0xE0 ? 2 : (c >= 0xC0 ? 1 : 0));
    uint32_t cp = c & (0x3F >> extra);
    while (extra-- > 0 && i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    }
    return cp;
}

} // namespace

bool FontAtlas::build(const std::string& fontPath) {
    _glyphs.clear();
    _pixels.clear();

    // Code points: ASCII and Latin-1 (TrueType); ASCII only (bitmap).
    std::vector<uint32_t> codepoints;
    for (uint32_t c = 32; c < 127; ++c) {
        codepoints.push_back(c);
    }

    std::vector<uint8_t> fontData = readFile(fontPath.empty() ? std::string() : fontPath);
    if (fontData.empty()) {
        const std::string system = findSystemFont();
        if (!system.empty()) {
            fontData = readFile(system);
        }
    }

    stbtt_fontinfo font{};
    _trueType = !fontData.empty() &&
                stbtt_InitFont(&font, fontData.data(), stbtt_GetFontOffsetForIndex(fontData.data(), 0)) != 0;

    struct Rendered {
        uint32_t cp;
        int w, h;
        float xoff, yoff, advance;
        std::vector<uint8_t> sdf;
    };
    std::vector<Rendered> rendered;

    if (_trueType) {
        for (uint32_t c = 160; c < 256; ++c) {
            codepoints.push_back(c);
        }
        _em                     = kEmPixels;
        const float scale       = stbtt_ScaleForPixelHeight(&font, _em);
        int ascent = 0, descent = 0, lineGap = 0;
        stbtt_GetFontVMetrics(&font, &ascent, &descent, &lineGap);
        _ascent  = static_cast<float>(ascent) * scale;
        _descent = static_cast<float>(-descent) * scale;
        _lineGap = static_cast<float>(lineGap) * scale;
        for (uint32_t cp : codepoints) {
            Rendered r{cp, 0, 0, 0, 0, 0, {}};
            int advance = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&font, static_cast<int>(cp), &advance, &lsb);
            r.advance = static_cast<float>(advance) * scale;
            int xo = 0, yo = 0;
            unsigned char* sdf = stbtt_GetCodepointSDF(&font, scale, static_cast<int>(cp), kPad, 128,
                                                       128.0f / static_cast<float>(kPad), &r.w, &r.h, &xo, &yo);
            if (sdf) {
                r.sdf.assign(sdf, sdf + static_cast<size_t>(r.w) * static_cast<size_t>(r.h));
                stbtt_FreeSDF(sdf, nullptr);
                r.xoff = static_cast<float>(xo);
                r.yoff = static_cast<float>(yo);
            }
            rendered.push_back(std::move(r));
        }
    } else {
        // bgfx's 8x16 VGA font, doubled to 16x32, then turned into an SDF.
        _em      = 32.0f;
        _ascent  = 26.0f;
        _descent = 6.0f;
        constexpr int kScale = 2;
        for (uint32_t cp : codepoints) {
            const int bw = 8 * kScale, bh = 16 * kScale;
            const auto inside = [&](int x, int y) {
                if (x < 0 || y < 0 || x >= bw || y >= bh) {
                    return false;
                }
                const uint8_t row = vga8x16[cp * 16 + static_cast<uint32_t>(y / kScale)];
                return (row & (0x80 >> (x / kScale))) != 0;
            };
            Rendered r{cp, bw + 2 * kPad, bh + 2 * kPad, static_cast<float>(-kPad),
                       static_cast<float>(-kPad) - _ascent, 16.0f, {}};
            r.sdf.resize(static_cast<size_t>(r.w) * static_cast<size_t>(r.h));
            for (int y = 0; y < r.h; ++y) {
                for (int x = 0; x < r.w; ++x) {
                    const int gx = x - kPad, gy = y - kPad;
                    const bool in = inside(gx, gy);
                    float best    = static_cast<float>(kPad);
                    for (int dy = -kPad; dy <= kPad; ++dy) {
                        for (int dx = -kPad; dx <= kPad; ++dx) {
                            if (inside(gx + dx, gy + dy) != in) {
                                best = std::min(best, std::sqrt(static_cast<float>(dx * dx + dy * dy)));
                            }
                        }
                    }
                    const float signedDist = (in ? 1.0f : -1.0f) * (best - 0.5f);
                    const float v          = 128.0f + signedDist * (128.0f / static_cast<float>(kPad));
                    r.sdf[static_cast<size_t>(y) * static_cast<size_t>(r.w) + static_cast<size_t>(x)] =
                        static_cast<uint8_t>(std::clamp(v, 0.0f, 255.0f));
                }
            }
            rendered.push_back(std::move(r));
        }
    }

    // Pack.
    Packer packer;
    struct Placed {
        size_t index;
        int x, y;
    };
    std::vector<Placed> placed;
    for (size_t i = 0; i < rendered.size(); ++i) {
        if (rendered[i].w > 0 && rendered[i].h > 0) {
            Placed p{i, 0, 0};
            packer.place(rendered[i].w, rendered[i].h, p.x, p.y);
            placed.push_back(p);
        }
    }
    _width  = kAtlasWidth;
    _height = nextPow2(static_cast<uint32_t>(std::max(packer.usedHeight(), 8)));
    _pixels.assign(static_cast<size_t>(_width) * _height, 0);
    for (const Placed& p : placed) {
        const Rendered& r = rendered[p.index];
        for (int y = 0; y < r.h; ++y) {
            std::copy_n(r.sdf.data() + static_cast<size_t>(y) * static_cast<size_t>(r.w), r.w,
                        _pixels.data() + static_cast<size_t>(p.y + y) * _width + static_cast<size_t>(p.x));
        }
        Glyph g;
        g.uv     = glm::vec4(static_cast<float>(p.x) / static_cast<float>(_width),
                             static_cast<float>(p.y) / static_cast<float>(_height),
                             static_cast<float>(p.x + r.w) / static_cast<float>(_width),
                             static_cast<float>(p.y + r.h) / static_cast<float>(_height));
        g.offset = glm::vec2(r.xoff, r.yoff);
        g.size   = glm::vec2(static_cast<float>(r.w), static_cast<float>(r.h));
        g.advance = r.advance;
        _glyphs[r.cp] = g;
    }
    // Glyphs without an outline (space) still advance.
    for (const Rendered& r : rendered) {
        if (_glyphs.count(r.cp) == 0) {
            Glyph g;
            g.advance     = r.advance > 0.0f ? r.advance : _em * 0.3f;
            _glyphs[r.cp] = g;
        }
    }
    return !_glyphs.empty();
}

const FontAtlas::Glyph* FontAtlas::find(uint32_t cp) const {
    auto it = _glyphs.find(cp);
    if (it == _glyphs.end()) {
        it = _glyphs.find('?');
    }
    return it == _glyphs.end() ? nullptr : &it->second;
}

float FontAtlas::measure(std::string_view text, float fontSizePixels) const {
    const float k = fontSizePixels / _em;
    float widest = 0.0f, line = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = nextCodepoint(text, i);
        if (cp == '\n') {
            widest = std::max(widest, line);
            line   = 0.0f;
            continue;
        }
        if (const Glyph* g = find(cp)) {
            line += g->advance * k;
        }
    }
    return std::max(widest, line);
}

FontAtlas::Layout FontAtlas::layout(
    std::string_view text,
    float fontSizePixels,
    int horizontal,
    int vertical,
    glm::vec2 pixelOffset) const {
    Layout out;
    const float k          = fontSizePixels / _em;
    const float lineHeight = (_ascent + _descent + _lineGap) * k;

    // Split into lines first (alignment needs each width).
    struct Line {
        std::vector<uint32_t> cps;
        float width = 0.0f;
    };
    std::vector<Line> lines(1);
    for (size_t i = 0; i < text.size();) {
        const uint32_t cp = nextCodepoint(text, i);
        if (cp == '\n') {
            lines.emplace_back();
            continue;
        }
        lines.back().cps.push_back(cp);
        if (const Glyph* g = find(cp)) {
            lines.back().width += g->advance * k;
        }
    }
    float blockWidth = 0.0f;
    for (const Line& l : lines) {
        blockWidth = std::max(blockWidth, l.width);
    }
    const float blockHeight = static_cast<float>(lines.size()) * lineHeight;

    // y is measured downward from the top of the block; baseline of line n.
    float topOffset = 0.0f; // block top, relative to the anchor, y down
    switch (vertical) {
    case 0: topOffset = 0.0f; break;
    case 1: topOffset = -blockHeight * 0.5f; break;
    case 2: topOffset = -blockHeight; break;
    default: topOffset = -_ascent * k; break; // baseline of the first line at the anchor
    }

    for (size_t n = 0; n < lines.size(); ++n) {
        const Line& line = lines[n];
        float penX = horizontal == 0 ? 0.0f : (horizontal == 1 ? -line.width * 0.5f : -line.width);
        const float baselineY = topOffset + static_cast<float>(n) * lineHeight + _ascent * k;
        for (uint32_t cp : line.cps) {
            const Glyph* g = find(cp);
            if (!g) {
                continue;
            }
            if (g->size.x > 0.0f) {
                const float left = penX + g->offset.x * k;
                const float topY = baselineY + g->offset.y * k; // y down
                Quad q;
                q.min = glm::vec2(left, -(topY + g->size.y * k)) + pixelOffset;
                q.max = glm::vec2(left + g->size.x * k, -topY) + pixelOffset;
                q.uv  = g->uv;
                out.quads.push_back(q);
            }
            penX += g->advance * k;
        }
    }
    const float left = horizontal == 0 ? 0.0f : (horizontal == 1 ? -blockWidth * 0.5f : -blockWidth);
    out.rect = glm::vec4(left + pixelOffset.x, -(topOffset + blockHeight) + pixelOffset.y,
                         left + blockWidth + pixelOffset.x, -topOffset + pixelOffset.y);
    return out;
}

} // namespace cesium_bgfx
