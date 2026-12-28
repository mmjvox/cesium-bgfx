#include "LoaderUtil.h"
#include "MiniXml.h"

#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>

namespace cesium_bgfx {

namespace {

using namespace detail;

// KML colours are aabbggrr.
bool parseKmlColor(const std::string& text, Color& out) {
    const std::string s = lower(trim(text));
    if (s.size() != 8) {
        return false;
    }
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    const auto byteAt = [&](size_t i) {
        return static_cast<float>(std::strtol(s.substr(i, 2).c_str(), nullptr, 16)) / 255.0f;
    };
    out = Color(byteAt(6), byteAt(4), byteAt(2), byteAt(0));
    return true;
}

struct KmlStyle {
    std::optional<Color> lineColor;
    std::optional<float> lineWidth;
    std::optional<Color> polyColor;
    std::optional<bool> polyFill;
    std::optional<bool> polyOutline;
    std::optional<std::string> iconHref;
    std::optional<float> iconScale;
    std::optional<Color> iconColor;
    std::optional<Color> labelColor;
    std::optional<float> labelScale;

    void overlay(const KmlStyle& o) {
        const auto take = [](auto& dst, const auto& src) {
            if (src) {
                dst = src;
            }
        };
        take(lineColor, o.lineColor);
        take(lineWidth, o.lineWidth);
        take(polyColor, o.polyColor);
        take(polyFill, o.polyFill);
        take(polyOutline, o.polyOutline);
        take(iconHref, o.iconHref);
        take(iconScale, o.iconScale);
        take(iconColor, o.iconColor);
        take(labelColor, o.labelColor);
        take(labelScale, o.labelScale);
    }
};

double toDouble(const std::string& s, double fallback) {
    char* end        = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? fallback : v;
}

KmlStyle readStyle(const XmlNode& node) {
    KmlStyle style;
    Color c;
    if (const XmlNode* line = node.child("LineStyle")) {
        if (parseKmlColor(line->childText("color"), c)) {
            style.lineColor = c;
        }
        if (line->child("width")) {
            style.lineWidth = static_cast<float>(toDouble(line->childText("width"), 1.0));
        }
    }
    if (const XmlNode* poly = node.child("PolyStyle")) {
        if (parseKmlColor(poly->childText("color"), c)) {
            style.polyColor = c;
        }
        if (poly->child("fill")) {
            style.polyFill = trim(poly->childText("fill")) != "0";
        }
        if (poly->child("outline")) {
            style.polyOutline = trim(poly->childText("outline")) != "0";
        }
    }
    if (const XmlNode* icon = node.child("IconStyle")) {
        if (parseKmlColor(icon->childText("color"), c)) {
            style.iconColor = c;
        }
        if (icon->child("scale")) {
            style.iconScale = static_cast<float>(toDouble(icon->childText("scale"), 1.0));
        }
        if (const XmlNode* i = icon->child("Icon")) {
            style.iconHref = trim(i->childText("href"));
        }
    }
    if (const XmlNode* label = node.child("LabelStyle")) {
        if (parseKmlColor(label->childText("color"), c)) {
            style.labelColor = c;
        }
        if (label->child("scale")) {
            style.labelScale = static_cast<float>(toDouble(label->childText("scale"), 1.0));
        }
    }
    return style;
}

std::vector<LonLatHeight> parseCoordinates(const std::string& text) {
    std::vector<LonLatHeight> out;
    std::istringstream in(text);
    std::string tuple;
    while (in >> tuple) {
        LonLatHeight p;
        std::vector<double> v;
        std::stringstream parts(tuple);
        std::string part;
        while (std::getline(parts, part, ',')) {
            v.push_back(toDouble(part, 0.0));
        }
        if (v.size() < 2) {
            continue;
        }
        p.lonDeg = v[0];
        p.latDeg = v[1];
        if (v.size() > 2) {
            p.heightMeters = v[2];
        }
        out.push_back(p);
    }
    return out;
}

struct Loader {
    Loader(const VectorStyleDefaults& d, VectorLoadResult& r) : defaults(d), result(r) {}
    const VectorStyleDefaults& defaults;
    VectorLoadResult& result;
    IdGenerator ids{"kml-"};
    std::map<std::string, KmlStyle> styles;           // by id (Style and resolved StyleMap)
    std::map<std::string, const XmlNode*> styleMaps;  // by id

    void collectStyles(const XmlNode& node) {
        for (const auto& c : node.children) {
            if (c->name == "Style" && !c->attribute("id").empty()) {
                styles[c->attribute("id")] = readStyle(*c);
            } else if (c->name == "StyleMap" && !c->attribute("id").empty()) {
                styleMaps[c->attribute("id")] = c.get();
            }
            collectStyles(*c);
        }
    }

    KmlStyle resolveUrl(const std::string& url, int depth = 0) const {
        std::string key = trim(url);
        if (!key.empty() && key[0] == '#') {
            key.erase(0, 1);
        }
        if (const auto it = styles.find(key); it != styles.end()) {
            return it->second;
        }
        if (const auto it = styleMaps.find(key); it != styleMaps.end() && depth < 4) {
            for (const auto& pair : it->second->children) {
                if (pair->name == "Pair" && trim(pair->childText("key")) == "normal") {
                    if (const XmlNode* inline_ = pair->child("Style")) {
                        return readStyle(*inline_);
                    }
                    return resolveUrl(pair->childText("styleUrl"), depth + 1);
                }
            }
        }
        return {};
    }

    KmlStyle styleOf(const XmlNode& placemark) const {
        KmlStyle style;
        if (placemark.child("styleUrl")) {
            style = resolveUrl(placemark.childText("styleUrl"));
        }
        if (const XmlNode* inlineStyle = placemark.child("Style")) {
            style.overlay(readStyle(*inlineStyle));
        } else if (const XmlNode* map = placemark.child("StyleMap")) {
            for (const auto& pair : map->children) {
                if (pair->name == "Pair" && trim(pair->childText("key")) == "normal") {
                    if (const XmlNode* s = pair->child("Style")) {
                        style.overlay(readStyle(*s));
                    } else {
                        style.overlay(resolveUrl(pair->childText("styleUrl")));
                    }
                }
            }
        }
        return style;
    }

    static HeightMode heightModeOf(const XmlNode& geometry) {
        const std::string mode = trim(geometry.childText("altitudeMode"));
        if (mode == "absolute") {
            return HeightMode::Absolute;
        }
        if (mode == "relativeToGround") {
            return HeightMode::RelativeToGround;
        }
        return HeightMode::ClampToGround; // KML default
    }

    void emitGeometry(const XmlNode& g, const XmlNode& placemark, const KmlStyle& style, const Entity& base, bool multi) {
        Entity e = base;
        e.id     = multi ? ids.next() : base.id;
        if (g.name == "Point") {
            const auto coords = parseCoordinates(g.childText("coordinates"));
            if (coords.empty()) {
                return;
            }
            VectorStyleDefaults d = defaults;
            d.heightMode          = heightModeOf(g);
            if (style.iconColor) {
                d.marker = *style.iconColor;
            }
            Entity point = makePointEntity(e.id, coords[0], d, base.name);
            point.name        = base.name;
            point.description = base.description;
            point.properties  = base.properties;
            point.parent      = base.parent;
            if (style.iconScale) {
                point.billboard->scale = *style.iconScale;
            }
            if (style.iconHref && !style.iconHref->empty() && style.iconHref->rfind("http", 0) != 0) {
                point.billboard->image = *style.iconHref; // local file
            }
            if (point.label) {
                if (style.labelColor) {
                    point.label->color = *style.labelColor;
                }
                if (style.labelScale) {
                    point.label->fontSizePixels *= *style.labelScale;
                }
            }
            result.entities.push_back(std::move(point));
        } else if (g.name == "LineString" || g.name == "LinearRing") {
            PolylineGraphics line;
            line.positions = parseCoordinates(g.childText("coordinates"));
            if (line.positions.size() < 2) {
                return;
            }
            line.heightMode  = heightModeOf(g);
            line.color       = style.lineColor.value_or(Color(1, 1, 1, 1));
            line.widthPixels = style.lineWidth.value_or(1.0f);
            e.polyline       = std::move(line);
            result.entities.push_back(std::move(e));
        } else if (g.name == "Polygon") {
            PolygonGraphics poly;
            const auto addRing = [&](const XmlNode* boundary) {
                if (!boundary) {
                    return;
                }
                if (const XmlNode* ring = boundary->child("LinearRing")) {
                    auto pts = parseCoordinates(ring->childText("coordinates"));
                    if (pts.size() >= 3) {
                        poly.rings.push_back(std::move(pts));
                    }
                }
            };
            addRing(g.child("outerBoundaryIs"));
            if (poly.rings.empty()) {
                return;
            }
            for (const auto& c : g.children) {
                if (c->name == "innerBoundaryIs") {
                    addRing(c.get());
                }
            }
            poly.heightMode   = heightModeOf(g);
            poly.fill         = style.polyFill.value_or(true);
            poly.outline      = style.polyOutline.value_or(true);
            poly.fillColor    = style.polyColor.value_or(Color(1, 1, 1, 1));
            poly.outlineColor = style.lineColor.value_or(Color(1, 1, 1, 1));
            poly.outlineWidthPixels = style.lineWidth.value_or(1.0f);
            e.polygon         = std::move(poly);
            result.entities.push_back(std::move(e));
        } else if (g.name == "MultiGeometry") {
            for (const auto& c : g.children) {
                emitGeometry(*c, placemark, style, base, true);
            }
        }
    }

    void readPlacemark(const XmlNode& pm, const std::string& parent) {
        Entity base;
        base.id          = pm.attribute("id").empty() ? ids.next() : pm.attribute("id");
        base.name        = trim(pm.childText("name"));
        base.description = trim(pm.childText("description"));
        base.parent      = parent;
        base.show        = trim(pm.childText("visibility")) != "0";
        if (!base.name.empty()) {
            base.properties.emplace_back("name", base.name);
        }
        if (!base.description.empty()) {
            base.properties.emplace_back("description", base.description);
        }
        if (const XmlNode* ext = pm.child("ExtendedData")) {
            for (const auto& d : ext->children) {
                if (d->name == "Data") {
                    base.properties.emplace_back(d->attribute("name"), trim(d->childText("value")));
                } else if (d->name == "SchemaData") {
                    for (const auto& sd : d->children) {
                        if (sd->name == "SimpleData") {
                            base.properties.emplace_back(sd->attribute("name"), trim(sd->text));
                        }
                    }
                }
            }
        }
        const KmlStyle style = styleOf(pm);
        const size_t before  = result.entities.size();
        for (const auto& c : pm.children) {
            if (c->name == "Point" || c->name == "LineString" || c->name == "LinearRing" || c->name == "Polygon") {
                emitGeometry(*c, pm, style, base, false);
            } else if (c->name == "MultiGeometry") {
                emitGeometry(*c, pm, style, base, true);
            }
        }
        if (result.entities.size() == before) {
            result.warnings.push_back("KML: placemark '" + base.name + "' has no supported geometry.");
        }
    }

    void visit(const XmlNode& c, const std::string& parent) {
        if (c.name == "Folder" || c.name == "Document") {
            Entity folder;
            folder.id     = c.attribute("id").empty() ? ids.next() : c.attribute("id");
            folder.name   = trim(c.childText("name"));
            folder.parent = parent;
            folder.show   = trim(c.childText("visibility")) != "0";
            result.entities.push_back(folder);
            walk(c, folder.id);
        } else if (c.name == "Placemark") {
            readPlacemark(c, parent);
        }
    }

    void walk(const XmlNode& node, const std::string& parent) {
        for (const auto& c : node.children) {
            visit(*c, parent);
        }
    }
};

} // namespace

VectorLoadResult loadKml(std::string_view text, const VectorStyleDefaults& defaults) {
    VectorLoadResult result;
    std::string error;
    const auto root = XmlParser::parse(text, error);
    if (!root) {
        result.errors.push_back(error);
        return result;
    }
    if (root->name != "kml" && root->name != "Document" && root->name != "Folder" && root->name != "Placemark") {
        result.errors.push_back("KML: root element is <" + root->name + ">, expected <kml>.");
        return result;
    }
    Loader loader(defaults, result);
    loader.collectStyles(*root);
    if (root->name == "kml") {
        loader.walk(*root, {});
    } else {
        loader.visit(*root, {});
    }
    return result;
}

} // namespace cesium_bgfx
