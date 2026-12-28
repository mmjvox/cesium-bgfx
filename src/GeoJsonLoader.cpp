#include "LoaderUtil.h"

#include <CesiumVectorData/GeoJsonDocument.h>
#include <CesiumVectorData/GeoJsonObject.h>

#include <cmath>
#include <cstddef>
#include <variant>

namespace cesium_bgfx {

namespace {

using namespace detail;
using CesiumUtility::JsonValue;

std::string jsonToString(const JsonValue& v) {
    if (v.isString()) {
        return v.getString();
    }
    if (v.isBool()) {
        return v.getBool() ? "true" : "false";
    }
    if (v.isNull()) {
        return "null";
    }
    if (v.isNumber()) {
        return formatNumber(v.getSafeNumberOrDefault<double>(0.0));
    }
    std::string out;
    if (v.isArray()) {
        out = "[";
        bool first = true;
        for (const JsonValue& item : v.getArray()) {
            out += (first ? "" : ",") + jsonToString(item);
            first = false;
        }
        return out + "]";
    }
    out = "{";
    bool first = true;
    for (const auto& [key, item] : v.getObject()) {
        out += (first ? "\"" : ",\"") + key + "\":" + jsonToString(item);
        first = false;
    }
    return out + "}";
}

struct Context {
    Context(const VectorStyleDefaults& d, VectorLoadResult& r) : defaults(d), result(r) {}
    const VectorStyleDefaults& defaults;
    VectorLoadResult& result;
    IdGenerator ids{"geojson-"};
};

struct FeatureInfo {
    std::string id;
    JsonValue::Object properties;
    bool hasProperties = false;
};

const JsonValue* find(const JsonValue::Object& o, const char* key) {
    const auto it = o.find(key);
    return it == o.end() ? nullptr : &it->second;
}

bool readColorProp(const JsonValue::Object& o, const char* key, Color& out) {
    if (const JsonValue* v = find(o, key); v && v->isString()) {
        return parseColor(v->getString(), out);
    }
    return false;
}

double readNumberProp(const JsonValue::Object& o, const char* key, double fallback) {
    const JsonValue* v = find(o, key);
    return v && v->isNumber() ? v->getSafeNumberOrDefault<double>(fallback) : fallback;
}

std::string titleOf(const JsonValue::Object& o) {
    for (const char* key : {"title", "name", "Name", "NAME", "label"}) {
        if (const JsonValue* v = find(o, key); v && v->isString()) {
            return v->getString();
        }
    }
    return {};
}

LonLatHeight toPosition(const glm::dvec3& c) { return {c.x, c.y, c.z}; }

std::vector<LonLatHeight> toPath(const std::vector<glm::dvec3>& coordinates) {
    std::vector<LonLatHeight> path;
    path.reserve(coordinates.size());
    for (const glm::dvec3& c : coordinates) {
        path.push_back(toPosition(c));
    }
    return path;
}

void fillCommon(Entity& e, const FeatureInfo& info, const std::string& id) {
    e.id = id;
    for (const auto& [key, value] : info.properties) {
        e.properties.emplace_back(key, jsonToString(value));
    }
    e.name = titleOf(info.properties);
    if (const JsonValue* d = find(info.properties, "description"); d && d->isString()) {
        e.description = d->getString();
    }
}

void emitGeometry(const CesiumVectorData::GeoJsonObject& object, const FeatureInfo& info, Context& ctx) {
    const VectorStyleDefaults& d = ctx.defaults;
    const JsonValue::Object& p   = info.properties;

    const auto emitPoint = [&](const glm::dvec3& c) {
        Entity e = makePointEntity(ctx.ids.next(), toPosition(c), d, titleOf(p));
        Color marker = d.marker;
        readColorProp(p, "marker-color", marker);
        e.billboard->color = marker;
        fillCommon(e, info, e.id);
        ctx.result.entities.push_back(std::move(e));
    };
    const auto emitLine = [&](const std::vector<glm::dvec3>& coords) {
        if (coords.size() < 2) {
            return;
        }
        Entity e;
        PolylineGraphics line;
        line.positions  = toPath(coords);
        line.heightMode = d.heightMode;
        line.color      = d.stroke;
        readColorProp(p, "stroke", line.color);
        line.opacity     = static_cast<float>(readNumberProp(p, "stroke-opacity", 1.0));
        line.widthPixels = static_cast<float>(readNumberProp(p, "stroke-width", d.strokeWidth));
        e.polyline       = std::move(line);
        fillCommon(e, info, ctx.ids.next());
        ctx.result.entities.push_back(std::move(e));
    };
    const auto emitPolygon = [&](const std::vector<std::vector<glm::dvec3>>& rings) {
        if (rings.empty() || rings[0].size() < 3) {
            return;
        }
        Entity e;
        PolygonGraphics poly;
        for (const auto& ring : rings) {
            poly.rings.push_back(toPath(ring));
        }
        poly.heightMode = d.heightMode;
        poly.fillColor  = d.fill;
        if (readColorProp(p, "fill", poly.fillColor) && find(p, "fill-opacity") == nullptr) {
            poly.fillColor.a = d.fill.a;
        }
        if (const JsonValue* v = find(p, "fill-opacity"); v && v->isNumber()) {
            poly.fillColor.a = static_cast<float>(v->getSafeNumberOrDefault<double>(d.fill.a));
        }
        poly.outlineColor      = d.stroke;
        readColorProp(p, "stroke", poly.outlineColor);
        poly.outlineColor.a   *= static_cast<float>(readNumberProp(p, "stroke-opacity", 1.0));
        poly.outlineWidthPixels = static_cast<float>(readNumberProp(p, "stroke-width", d.strokeWidth));
        e.polygon               = std::move(poly);
        fillCommon(e, info, ctx.ids.next());
        ctx.result.entities.push_back(std::move(e));
    };

    std::visit(
        [&](const auto& g) {
            using T = std::decay_t<decltype(g)>;
            if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonPoint>) {
                emitPoint(g.coordinates);
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonMultiPoint>) {
                for (const glm::dvec3& c : g.coordinates) {
                    emitPoint(c);
                }
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonLineString>) {
                emitLine(g.coordinates);
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonMultiLineString>) {
                for (const auto& line : g.coordinates) {
                    emitLine(line);
                }
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonPolygon>) {
                emitPolygon(g.coordinates);
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonMultiPolygon>) {
                for (const auto& polygon : g.coordinates) {
                    emitPolygon(polygon);
                }
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonGeometryCollection>) {
                for (const auto& child : g.geometries) {
                    emitGeometry(child, info, ctx);
                }
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonFeature>) {
                FeatureInfo inner;
                if (std::holds_alternative<std::string>(g.id)) {
                    inner.id = std::get<std::string>(g.id);
                } else if (std::holds_alternative<int64_t>(g.id)) {
                    inner.id = std::to_string(std::get<int64_t>(g.id));
                }
                if (g.properties) {
                    inner.properties    = *g.properties;
                    inner.hasProperties = true;
                }
                if (!inner.id.empty()) {
                    inner.properties.emplace("id", JsonValue(inner.id));
                }
                if (g.geometry) {
                    emitGeometry(*g.geometry, inner, ctx);
                }
            } else if constexpr (std::is_same_v<T, CesiumVectorData::GeoJsonFeatureCollection>) {
                for (const auto& feature : g.features) {
                    emitGeometry(feature, info, ctx);
                }
            }
        },
        object.value);
}

} // namespace

VectorLoadResult loadGeoJson(std::string_view text, const VectorStyleDefaults& defaults) {
    VectorLoadResult result;
    const auto parsed = CesiumVectorData::GeoJsonDocument::fromGeoJson(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(text.data()), text.size()));
    result.errors   = parsed.errors.errors;
    result.warnings = parsed.errors.warnings;
    if (!parsed.value) {
        if (result.errors.empty()) {
            result.errors.push_back("GeoJSON: could not parse the document.");
        }
        return result;
    }
    Context ctx(defaults, result);
    emitGeometry(parsed.value->rootObject, FeatureInfo{}, ctx);
    return result;
}

} // namespace cesium_bgfx
