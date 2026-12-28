#include "LoaderUtil.h"

#include <cesium_bgfx/VectorLoaders.h>

#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace cesium_bgfx {

bool parseColor(std::string_view text, Color& out) {
    const std::string s = detail::lower(detail::trim(text));
    if (s.empty()) {
        return false;
    }
    if (s[0] == '#') {
        std::string hex = s.substr(1);
        if (hex.size() == 3 || hex.size() == 4) {
            std::string expanded;
            for (char c : hex) {
                expanded += c;
                expanded += c;
            }
            hex = expanded;
        }
        if (hex.size() != 6 && hex.size() != 8) {
            return false;
        }
        for (char c : hex) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                return false;
            }
        }
        const auto byteAt = [&](size_t i) {
            return static_cast<float>(std::strtol(hex.substr(i, 2).c_str(), nullptr, 16)) / 255.0f;
        };
        out = Color(byteAt(0), byteAt(2), byteAt(4), hex.size() == 8 ? byteAt(6) : 1.0f);
        return true;
    }
    static const std::map<std::string, Color> kNamed = {
        {"black", {0, 0, 0, 1}},          {"white", {1, 1, 1, 1}},         {"red", {1, 0, 0, 1}},
        {"green", {0, 0.502f, 0, 1}},     {"lime", {0, 1, 0, 1}},          {"blue", {0, 0, 1, 1}},
        {"yellow", {1, 1, 0, 1}},         {"cyan", {0, 1, 1, 1}},          {"aqua", {0, 1, 1, 1}},
        {"magenta", {1, 0, 1, 1}},        {"fuchsia", {1, 0, 1, 1}},       {"orange", {1, 0.647f, 0, 1}},
        {"purple", {0.502f, 0, 0.502f, 1}}, {"gray", {0.502f, 0.502f, 0.502f, 1}},
        {"grey", {0.502f, 0.502f, 0.502f, 1}}, {"silver", {0.753f, 0.753f, 0.753f, 1}},
        {"brown", {0.647f, 0.165f, 0.165f, 1}}, {"pink", {1, 0.753f, 0.796f, 1}},
        {"navy", {0, 0, 0.502f, 1}},      {"teal", {0, 0.502f, 0.502f, 1}}, {"maroon", {0.502f, 0, 0, 1}},
        {"olive", {0.502f, 0.502f, 0, 1}}, {"gold", {1, 0.843f, 0, 1}},    {"transparent", {0, 0, 0, 0}},
    };
    const auto it = kNamed.find(s);
    if (it == kNamed.end()) {
        return false;
    }
    out = it->second;
    return true;
}

VectorFormat detectVectorFormat(std::string_view fileName, std::string_view text) {
    const std::string name = detail::lower(fileName);
    const auto endsWith    = [&](const char* suffix) {
        const std::string s(suffix);
        return name.size() >= s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0;
    };
    if (endsWith(".kml")) {
        return VectorFormat::Kml;
    }
    if (endsWith(".czml")) {
        return VectorFormat::Czml;
    }
    if (endsWith(".geojson") || endsWith(".json")) {
        // A .json file may hold CZML: an array whose first packet is "document".
        if (text.find("\"version\"") != std::string_view::npos && text.find("\"CZML\"") != std::string_view::npos) {
            return VectorFormat::Czml;
        }
        return VectorFormat::GeoJson;
    }
    const std::string head = detail::trim(text.substr(0, 256));
    if (!head.empty() && head[0] == '<') {
        return VectorFormat::Kml;
    }
    if (!head.empty() && head[0] == '[') {
        return VectorFormat::Czml;
    }
    return VectorFormat::GeoJson;
}

VectorLoadResult loadVector(VectorFormat format, std::string_view text, const VectorStyleDefaults& defaults) {
    if (format == VectorFormat::Auto) {
        format = detectVectorFormat({}, text);
    }
    switch (format) {
    case VectorFormat::Kml:
        return loadKml(text, defaults);
    case VectorFormat::Czml:
        return loadCzml(text, defaults);
    default:
        return loadGeoJson(text, defaults);
    }
}

VectorLoadResult loadVectorFile(const std::string& path, VectorFormat format, const VectorStyleDefaults& defaults) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        VectorLoadResult result;
        result.errors.push_back("Cannot open '" + path + "'.");
        return result;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    if (format == VectorFormat::Auto) {
        format = detectVectorFormat(path, text);
    }
    return loadVector(format, text, defaults);
}

} // namespace cesium_bgfx
