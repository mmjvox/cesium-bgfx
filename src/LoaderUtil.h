#pragma once

// Internal helpers shared by the GeoJSON / KML / CZML loaders.

#include <cesium_bgfx/Entity.h>
#include <cesium_bgfx/VectorLoaders.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace cesium_bgfx::detail {

inline std::string trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return std::string(s.substr(b, e - b));
}

inline std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

inline std::string formatNumber(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.15g", v);
    return buf;
}

// Hands out ids that are unique inside one load.
class IdGenerator {
public:
    explicit IdGenerator(std::string prefix = "e") : _prefix(std::move(prefix)) {}
    std::string next() { return _prefix + std::to_string(_counter++); }

private:
    std::string _prefix;
    size_t _counter = 0;
};

inline Color withOpacity(Color c, float opacity) {
    c.a *= opacity;
    return c;
}

// A point entity: marker billboard plus optional label.
inline Entity makePointEntity(
    std::string id,
    const LonLatHeight& position,
    const VectorStyleDefaults& d,
    const std::string& labelText) {
    Entity e;
    e.id             = std::move(id);
    e.position.value = position;
    BillboardGraphics b;
    b.image      = "builtin:pin";
    b.color      = d.marker;
    b.vertical   = VerticalAnchor::Bottom;
    b.heightMode = d.heightMode;
    b.declutter  = false;
    e.billboard  = b;
    if (d.labelPoints && !labelText.empty()) {
        LabelGraphics l;
        l.text        = labelText;
        l.heightMode  = d.heightMode;
        l.pixelOffset = {10.0f, 14.0f};
        l.vertical    = VerticalAnchor::Center;
        e.label       = l;
    }
    return e;
}

} // namespace cesium_bgfx::detail
