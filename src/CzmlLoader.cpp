#include "LoaderUtil.h"

#include <CesiumGeospatial/Ellipsoid.h>

#include <rapidjson/document.h>

#include <cmath>
#include <map>
#include <unordered_map>

namespace cesium_bgfx {

namespace {

using namespace detail;
using Value = rapidjson::Value;

constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

const Value* member(const Value& v, const char* key) {
    if (!v.IsObject()) {
        return nullptr;
    }
    const auto it = v.FindMember(key);
    return it == v.MemberEnd() ? nullptr : &it->value;
}

// CZML properties may be a plain value, an object, or an array of intervals
// (objects); the first interval is used.
const Value* firstInterval(const Value* v) {
    if (v && v->IsArray()) {
        return v->Empty() ? nullptr : &(*v)[0];
    }
    return v;
}

std::string stringOf(const Value* v) {
    v = firstInterval(v);
    if (!v) {
        return {};
    }
    if (v->IsString()) {
        return v->GetString();
    }
    if (v->IsObject()) {
        for (const char* key : {"string", "uri", "reference"}) {
            if (const Value* s = member(*v, key); s && s->IsString()) {
                return s->GetString();
            }
        }
    }
    return {};
}

bool boolOf(const Value* v, bool fallback) {
    v = firstInterval(v);
    if (!v) {
        return fallback;
    }
    if (v->IsBool()) {
        return v->GetBool();
    }
    if (v->IsObject()) {
        if (const Value* b = member(*v, "boolean"); b && b->IsBool()) {
            return b->GetBool();
        }
    }
    return fallback;
}

double numberOf(const Value* v, double fallback) {
    v = firstInterval(v);
    if (!v) {
        return fallback;
    }
    if (v->IsNumber()) {
        return v->GetDouble();
    }
    if (v->IsObject()) {
        if (const Value* n = member(*v, "number"); n) {
            if (n->IsNumber()) {
                return n->GetDouble();
            }
            if (n->IsArray() && n->Size() == 1 && (*n)[0].IsNumber()) {
                return (*n)[0].GetDouble();
            }
        }
    }
    return fallback;
}

std::vector<double> numbers(const Value* v) {
    std::vector<double> out;
    if (v && v->IsArray()) {
        for (const Value& n : v->GetArray()) {
            if (n.IsNumber()) {
                out.push_back(n.GetDouble());
            }
        }
    }
    return out;
}

bool colorOf(const Value* v, Color& out) {
    v = firstInterval(v);
    if (!v) {
        return false;
    }
    if (v->IsString()) {
        return parseColor(v->GetString(), out);
    }
    if (!v->IsObject()) {
        return false;
    }
    if (const Value* rgba = member(*v, "rgba")) {
        const auto n = numbers(rgba);
        if (n.size() == 4) {
            out = Color(static_cast<float>(n[0] / 255.0), static_cast<float>(n[1] / 255.0),
                        static_cast<float>(n[2] / 255.0), static_cast<float>(n[3] / 255.0));
            return true;
        }
        if (n.size() == 3) {
            out = Color(static_cast<float>(n[0] / 255.0), static_cast<float>(n[1] / 255.0),
                        static_cast<float>(n[2] / 255.0), 1.0f);
            return true;
        }
    }
    if (const Value* rgbaf = member(*v, "rgbaf")) {
        const auto n = numbers(rgbaf);
        if (n.size() == 4) {
            out = Color(static_cast<float>(n[0]), static_cast<float>(n[1]), static_cast<float>(n[2]),
                        static_cast<float>(n[3]));
            return true;
        }
    }
    if (const Value* s = member(*v, "string"); s && s->IsString()) {
        return parseColor(s->GetString(), out);
    }
    return false;
}

// A material is {solidColor|polylineGlow|polylineDash|...: {color: ...}}.
struct Material {
    Color color{1, 1, 1, 1};
    bool found = false;
    LineStyle lineStyle = LineStyle::Solid;
    float glowPower     = 0.25f;
    float dashLength    = 16.0f;
};

Material materialOf(const Value* v) {
    Material m;
    v = firstInterval(v);
    if (!v || !v->IsObject()) {
        return m;
    }
    for (const char* kind : {"solidColor", "polylineGlow", "polylineDash", "polylineOutline", "grid", "stripe", "checkerboard"}) {
        const Value* mat = member(*v, kind);
        if (!mat) {
            continue;
        }
        if (const Value* c = member(*mat, "color")) {
            m.found = colorOf(c, m.color);
        } else if (const Value* c2 = member(*mat, "evenColor")) {
            m.found = colorOf(c2, m.color);
        }
        if (std::string(kind) == "polylineGlow") {
            m.lineStyle = LineStyle::Glow;
            m.glowPower = static_cast<float>(numberOf(member(*mat, "glowPower"), 0.25));
        } else if (std::string(kind) == "polylineDash") {
            m.lineStyle  = LineStyle::Dashed;
            m.dashLength = static_cast<float>(numberOf(member(*mat, "dashLength"), 16.0));
        }
        return m;
    }
    return m;
}

HeightMode heightRefOf(const Value* v, HeightMode fallback) {
    const std::string s = stringOf(v);
    if (s == "CLAMP_TO_GROUND") {
        return HeightMode::ClampToGround;
    }
    if (s == "RELATIVE_TO_GROUND") {
        return HeightMode::RelativeToGround;
    }
    if (s == "NONE") {
        return HeightMode::Absolute;
    }
    return fallback;
}

HorizontalAnchor horizontalOf(const Value* v, HorizontalAnchor fallback) {
    const std::string s = stringOf(v);
    if (s == "LEFT") {
        return HorizontalAnchor::Left;
    }
    if (s == "RIGHT") {
        return HorizontalAnchor::Right;
    }
    if (s == "CENTER") {
        return HorizontalAnchor::Center;
    }
    return fallback;
}

VerticalAnchor verticalOf(const Value* v, VerticalAnchor fallback) {
    const std::string s = stringOf(v);
    if (s == "TOP") {
        return VerticalAnchor::Top;
    }
    if (s == "BOTTOM") {
        return VerticalAnchor::Bottom;
    }
    if (s == "BASELINE") {
        return VerticalAnchor::Baseline;
    }
    if (s == "CENTER") {
        return VerticalAnchor::Center;
    }
    return fallback;
}

glm::vec2 vec2Of(const Value* v, glm::vec2 fallback) {
    v = firstInterval(v);
    if (v && v->IsObject()) {
        const auto n = numbers(member(*v, "cartesian2"));
        if (n.size() == 2) {
            return {static_cast<float>(n[0]), static_cast<float>(n[1])};
        }
    }
    return fallback;
}

LonLatHeight fromCartesian(double x, double y, double z) {
    const auto c = CesiumGeospatial::Ellipsoid::WGS84.cartesianToCartographic(glm::dvec3(x, y, z));
    if (!c) {
        return {};
    }
    return {c->longitude * kRadToDeg, c->latitude * kRadToDeg, c->height};
}

// Reads cartographicDegrees / cartographicRadians / cartesian into positions.
// With `stride` 3 the array is a list of positions; for time-tagged data the
// caller passes stride 4 and receives the samples.
bool positionsOf(const Value& obj, std::vector<LonLatHeight>& out, std::vector<double>* times = nullptr) {
    const auto read = [&](const char* key, int kind) {
        const Value* arr = member(obj, key);
        if (!arr) {
            return false;
        }
        const auto n = numbers(arr);
        size_t stride = 3;
        if (times && n.size() % 4 == 0 && n.size() != 3) {
            stride = 4;
        }
        const size_t skip = stride == 4 ? 1 : 0;
        for (size_t i = 0; i + stride <= n.size(); i += stride) {
            if (stride == 4 && times) {
                times->push_back(n[i]);
            }
            const double a = n[i + skip], b = n[i + skip + 1], c = n[i + skip + 2];
            if (kind == 0) {
                out.push_back({a, b, c});
            } else if (kind == 1) {
                out.push_back({a * kRadToDeg, b * kRadToDeg, c});
            } else {
                out.push_back(fromCartesian(a, b, c));
            }
        }
        return true;
    };
    return read("cartographicDegrees", 0) || read("cartographicRadians", 1) || read("cartesian", 2);
}

struct Loader {
    Loader(const VectorStyleDefaults& d, VectorLoadResult& r) : defaults(d), result(r) {}
    const VectorStyleDefaults& defaults;
    VectorLoadResult& result;
    IdGenerator ids{"czml-"};
    std::unordered_map<std::string, size_t> index;

    void applyPacket(Entity& e, const Value& packet) {
        if (const Value* n = member(packet, "name"); n && n->IsString()) {
            e.name = n->GetString();
        }
        if (const Value* d = member(packet, "description")) {
            e.description = stringOf(d);
        }
        if (const Value* p = member(packet, "parent"); p && p->IsString()) {
            e.parent = p->GetString();
        }
        if (const Value* a = member(packet, "availability")) {
            e.availability = a->IsString() ? a->GetString() : std::string();
        }
        if (const Value* s = member(packet, "show")) {
            e.show = boolOf(s, true);
        }
        if (const Value* props = member(packet, "properties"); props && props->IsObject()) {
            for (const auto& m : props->GetObject()) {
                const Value* v = firstInterval(&m.value);
                std::string text;
                if (v && v->IsObject()) {
                    for (const char* key : {"string", "number", "boolean"}) {
                        if (const Value* inner = member(*v, key)) {
                            text = inner->IsString() ? inner->GetString()
                                   : inner->IsBool() ? (inner->GetBool() ? "true" : "false")
                                   : inner->IsNumber() ? formatNumber(inner->GetDouble()) : std::string();
                            break;
                        }
                    }
                } else if (v && v->IsString()) {
                    text = v->GetString();
                } else if (v && v->IsNumber()) {
                    text = formatNumber(v->GetDouble());
                } else if (v && v->IsBool()) {
                    text = v->GetBool() ? "true" : "false";
                }
                e.properties.emplace_back(m.name.GetString(), text);
            }
        }

        if (const Value* pos = firstInterval(member(packet, "position")); pos && pos->IsObject()) {
            std::vector<LonLatHeight> values;
            std::vector<double> times;
            if (positionsOf(*pos, values, &times) && !values.empty()) {
                e.position.value = values.front();
                if (!times.empty() && times.size() == values.size()) {
                    e.position.samples.clear();
                    for (size_t i = 0; i < values.size(); ++i) {
                        e.position.samples.push_back({times[i], values[i]});
                    }
                    e.position.epoch = stringOf(member(*pos, "epoch"));
                    const std::string algo = stringOf(member(*pos, "interpolationAlgorithm"));
                    e.position.interpolationAlgorithm = algo.empty() ? "LINEAR" : algo;
                    e.position.interpolationDegree = static_cast<int>(numberOf(member(*pos, "interpolationDegree"), 1.0));
                }
            }
        }

        if (const Value* v = firstInterval(member(packet, "polyline")); v && v->IsObject() && boolOf(member(*v, "show"), true)) {
            PolylineGraphics line = e.polyline.value_or(PolylineGraphics{});
            if (const Value* pos = firstInterval(member(*v, "positions")); pos && pos->IsObject()) {
                line.positions.clear();
                positionsOf(*pos, line.positions);
            }
            line.widthPixels = static_cast<float>(numberOf(member(*v, "width"), line.widthPixels));
            const Material m = materialOf(member(*v, "material"));
            if (m.found) {
                line.color = m.color;
            }
            line.style = m.lineStyle;
            line.glowPower = m.glowPower * 4.0f;
            line.dashLengthPixels = m.dashLength;
            line.heightMode = boolOf(member(*v, "clampToGround"), false) ? HeightMode::ClampToGround : HeightMode::Absolute;
            if (line.positions.size() >= 2) {
                e.polyline = std::move(line);
            }
        }

        if (const Value* v = firstInterval(member(packet, "polygon")); v && v->IsObject() && boolOf(member(*v, "show"), true)) {
            PolygonGraphics poly = e.polygon.value_or(PolygonGraphics{});
            if (const Value* pos = firstInterval(member(*v, "positions")); pos && pos->IsObject()) {
                std::vector<LonLatHeight> ring;
                positionsOf(*pos, ring);
                poly.rings.clear();
                poly.rings.push_back(std::move(ring));
            }
            if (const Value* holes = member(*v, "holes"); holes && poly.rings.size() == 1) {
                const Value* h = firstInterval(holes);
                if (h && h->IsObject()) {
                    // A single hole is {cartographicDegrees: [...]}; several are an array of those.
                    std::vector<LonLatHeight> ring;
                    if (positionsOf(*h, ring) && ring.size() >= 3) {
                        poly.rings.push_back(std::move(ring));
                    }
                }
            }
            const Material m = materialOf(member(*v, "material"));
            if (m.found) {
                poly.fillColor = m.color;
            }
            poly.fill    = boolOf(member(*v, "fill"), true);
            poly.outline = boolOf(member(*v, "outline"), false);
            colorOf(member(*v, "outlineColor"), poly.outlineColor);
            poly.outlineWidthPixels = static_cast<float>(numberOf(member(*v, "outlineWidth"), 1.0));
            poly.heightMode         = heightRefOf(member(*v, "heightReference"), poly.heightMode);
            if (!poly.rings.empty() && poly.rings[0].size() >= 3) {
                e.polygon = std::move(poly);
            }
        }

        if (const Value* v = firstInterval(member(packet, "billboard")); v && v->IsObject() && boolOf(member(*v, "show"), true)) {
            BillboardGraphics b = e.billboard.value_or(BillboardGraphics{});
            const std::string image = stringOf(member(*v, "image"));
            if (!image.empty()) {
                b.image = image;
            }
            b.scale = static_cast<float>(numberOf(member(*v, "scale"), b.scale));
            colorOf(member(*v, "color"), b.color);
            b.widthPixels  = static_cast<float>(numberOf(member(*v, "width"), b.widthPixels));
            b.heightPixels = static_cast<float>(numberOf(member(*v, "height"), b.heightPixels));
            b.horizontal   = horizontalOf(member(*v, "horizontalOrigin"), b.horizontal);
            b.vertical     = verticalOf(member(*v, "verticalOrigin"), b.vertical);
            b.pixelOffset  = vec2Of(member(*v, "pixelOffset"), b.pixelOffset);
            b.heightMode   = heightRefOf(member(*v, "heightReference"), b.heightMode);
            e.billboard    = std::move(b);
        }

        if (const Value* v = firstInterval(member(packet, "label")); v && v->IsObject() && boolOf(member(*v, "show"), true)) {
            LabelGraphics l = e.label.value_or(LabelGraphics{});
            const std::string text = stringOf(member(*v, "text"));
            if (!text.empty()) {
                l.text = text;
            }
            colorOf(member(*v, "fillColor"), l.color);
            colorOf(member(*v, "outlineColor"), l.outlineColor);
            l.outlineWidth = static_cast<float>(numberOf(member(*v, "outlineWidth"), l.outlineWidth));
            // font: "14pt Lucida Console" / "20px sans-serif"
            const std::string font = stringOf(member(*v, "font"));
            if (!font.empty()) {
                char* end          = nullptr;
                const double size = std::strtod(font.c_str(), &end);
                if (end != font.c_str()) {
                    l.fontSizePixels = static_cast<float>(std::string(end).rfind("pt", 0) == 0 ? size * 4.0 / 3.0 : size);
                }
            }
            l.fontSizePixels *= static_cast<float>(numberOf(member(*v, "scale"), 1.0));
            l.horizontal  = horizontalOf(member(*v, "horizontalOrigin"), l.horizontal);
            l.vertical    = verticalOf(member(*v, "verticalOrigin"), l.vertical);
            l.pixelOffset = vec2Of(member(*v, "pixelOffset"), l.pixelOffset);
            l.heightMode  = heightRefOf(member(*v, "heightReference"), l.heightMode);
            if (!l.text.empty()) {
                e.label = std::move(l);
            }
        }

        if (const Value* v = firstInterval(member(packet, "model")); v && v->IsObject() && boolOf(member(*v, "show"), true)) {
            ModelGraphics m = e.model.value_or(ModelGraphics{});
            const std::string uri = stringOf(member(*v, "gltf"));
            if (!uri.empty()) {
                m.uri = uri;
            }
            m.scale      = static_cast<float>(numberOf(member(*v, "scale"), m.scale));
            m.heightMode = heightRefOf(member(*v, "heightReference"), m.heightMode);
            if (!m.uri.empty()) {
                e.model = std::move(m);
            }
        }
        if (member(packet, "orientation")) {
            result.warnings.push_back("CZML: 'orientation' is not supported yet; models use heading/pitch/roll 0.");
        }
    }
};

} // namespace

VectorLoadResult loadCzml(std::string_view text, const VectorStyleDefaults& defaults) {
    VectorLoadResult result;
    rapidjson::Document doc;
    doc.Parse(text.data(), text.size());
    if (doc.HasParseError()) {
        result.errors.push_back("CZML: JSON error at offset " + std::to_string(doc.GetErrorOffset()) + ".");
        return result;
    }
    if (!doc.IsArray()) {
        result.errors.push_back("CZML: expected an array of packets.");
        return result;
    }
    Loader loader(defaults, result);
    for (const Value& packet : doc.GetArray()) {
        if (!packet.IsObject()) {
            result.warnings.push_back("CZML: skipped a packet that is not an object.");
            continue;
        }
        const Value* idValue = member(packet, "id");
        const std::string id = idValue && idValue->IsString() ? idValue->GetString() : loader.ids.next();
        if (id == "document") {
            continue; // clock and version: handled by the time-dynamic layer later
        }
        // Later packets with the same id update the entity.
        auto found = loader.index.find(id);
        if (found == loader.index.end()) {
            Entity e;
            e.id = id;
            result.entities.push_back(std::move(e));
            found = loader.index.emplace(id, result.entities.size() - 1).first;
        }
        loader.applyPacket(result.entities[found->second], packet);
    }
    // Drop entities that carry nothing drawable and nothing else (empty updates).
    return result;
}

} // namespace cesium_bgfx
