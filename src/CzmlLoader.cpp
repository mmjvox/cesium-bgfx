#include "LoaderUtil.h"

#include <cesium_bgfx/SampledPositionProperty.h>
#include <cesium_bgfx/VectorMath.h>

#include <CesiumGeospatial/Ellipsoid.h>

#include <rapidjson/document.h>

#include <algorithm>
#include <cmath>
#include <limits>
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

// ---- time-dynamic values ----------------------------------------------------

std::optional<JulianDate> timeOf(const Value* v) {
    v = firstInterval(v);
    if (v && v->IsString()) {
        return JulianDate::parseIso8601(v->GetString());
    }
    return std::nullopt;
}

ExtrapolationType extrapolationOf(const Value* v, ExtrapolationType fallback) {
    const std::string s = stringOf(v);
    if (s == "NONE") {
        return ExtrapolationType::None;
    }
    if (s == "HOLD") {
        return ExtrapolationType::Hold;
    }
    if (s == "EXTRAPOLATE") {
        return ExtrapolationType::Extrapolate;
    }
    return fallback;
}

// A position sample as read from a CZML array.
struct TimedPosition {
    JulianDate time;
    double seconds = 0.0; // after the epoch
    LonLatHeight llh;
    glm::dvec3 ecef{0.0};
    std::optional<glm::dvec3> velocity;
};

constexpr double kDegToRadC = 3.14159265358979323846 / 180.0;

// Reads the time-tagged position arrays of one CZML position object. Returns
// false if the object holds untagged (constant) data or nothing usable.
bool readTimedPositions(const Value& obj, const JulianDate& fallbackEpoch, std::vector<TimedPosition>& out,
                        std::string& epochText, std::vector<std::string>& warnings) {
    const char* keys[] = {"cartographicDegrees", "cartographicRadians", "cartesian", "cartesianVelocity"};
    const Value* arr = nullptr;
    int kind         = -1;
    for (int k = 0; k < 4; ++k) {
        if (const Value* a = member(obj, keys[k]); a && a->IsArray()) {
            arr  = a;
            kind = k;
            break;
        }
    }
    if (!arr || arr->Empty()) {
        return false;
    }
    const Value* epochValue = member(obj, "epoch");
    const std::optional<JulianDate> epoch = timeOf(epochValue);
    const bool isoTimes = (*arr)[0].IsString();
    if (!epoch && !isoTimes) {
        return false; // constant position(s)
    }
    const size_t stride = kind == 3 ? 7 : 4;
    const size_t count  = arr->Size() / stride;
    if (count == 0 || arr->Size() % stride != 0) {
        warnings.push_back("CZML: position array length is not a multiple of " + std::to_string(stride) + "; trailing values ignored.");
    }
    if (member(obj, "referenceFrame") && stringOf(member(obj, "referenceFrame")) == "INERTIAL") {
        warnings.push_back("CZML: INERTIAL position reference frame is not supported; treated as FIXED.");
    }
    const JulianDate base = epoch.value_or(fallbackEpoch);
    if (epochText.empty()) {
        epochText = epoch ? stringOf(epochValue) : std::string();
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t o = i * stride;
        double values[6] = {0, 0, 0, 0, 0, 0};
        bool good        = true;
        for (size_t j = 1; j < stride; ++j) {
            const Value& n = (*arr)[static_cast<rapidjson::SizeType>(o + j)];
            good &= n.IsNumber();
            values[j - 1] = n.IsNumber() ? n.GetDouble() : 0.0;
        }
        const Value& t = (*arr)[static_cast<rapidjson::SizeType>(o)];
        TimedPosition p;
        if (t.IsString()) {
            const auto time = JulianDate::parseIso8601(t.GetString());
            if (!time) {
                good = false;
            } else {
                p.time = *time;
            }
        } else if (t.IsNumber()) {
            p.time = base.addSeconds(t.GetDouble());
        } else {
            good = false;
        }
        if (!good) {
            warnings.push_back("CZML: skipped an invalid position sample.");
            continue;
        }
        if (kind == 0) {
            p.llh  = {values[0], values[1], values[2]};
            p.ecef = vectormath::toEcef(p.llh);
        } else if (kind == 1) {
            p.llh  = {values[0] / kDegToRadC, values[1] / kDegToRadC, values[2]};
            p.ecef = vectormath::toEcef(p.llh);
        } else {
            p.ecef = glm::dvec3(values[0], values[1], values[2]);
            p.llh  = fromCartesian(values[0], values[1], values[2]);
            if (kind == 3) {
                p.velocity = glm::dvec3(values[3], values[4], values[5]);
            }
        }
        out.push_back(p);
    }
    return !out.empty();
}

struct Loader {
    Loader(const VectorStyleDefaults& d, VectorLoadResult& r) : defaults(d), result(r) {}
    const VectorStyleDefaults& defaults;
    VectorLoadResult& result;
    IdGenerator ids{"czml-"};
    std::unordered_map<std::string, size_t> index;
    // Sampled positions per entity are accumulated here and finished at the end.
    struct Sampled {
        std::vector<TimedPosition> samples;
        InterpolationAlgorithm algorithm = InterpolationAlgorithm::Linear;
        int degree                      = 1;
        ExtrapolationType before = ExtrapolationType::None, after = ExtrapolationType::None;
        double beforeDuration = std::numeric_limits<double>::infinity();
        double afterDuration  = std::numeric_limits<double>::infinity();
    };
    std::unordered_map<std::string, Sampled> sampled;

    JulianDate defaultEpoch() const { return result.clock ? result.clock->startTime : JulianDate(); }

    void applyClock(const Value& clock) {
        ClockSettings c;
        bool any = false;
        if (const Value* i = firstInterval(member(clock, "interval")); i && i->IsString()) {
            if (const auto interval = TimeInterval::parse(i->GetString())) {
                c.startTime = interval->start;
                c.stopTime  = interval->stop;
                any         = true;
            }
        }
        c.currentTime = timeOf(member(clock, "currentTime")).value_or(c.startTime);
        c.multiplier  = numberOf(member(clock, "multiplier"), 1.0);
        const std::string range = stringOf(member(clock, "range"));
        c.range = range == "CLAMPED" ? ClockRange::Clamped : range == "LOOP_STOP" ? ClockRange::LoopStop : ClockRange::Unbounded;
        if (c.range != ClockRange::Unbounded && !any) {
            c.range = ClockRange::Unbounded; // no interval to bound by
        }
        c.shouldAnimate = true;
        if (any || member(clock, "currentTime")) {
            result.clock = c;
        }
    }

    void applyAvailability(Entity& e, const Value& availability) {
        const auto add = [&](const Value& v) {
            if (v.IsString() && e.availabilityIntervals.addIso(v.GetString())) {
                if (e.availability.empty()) {
                    e.availability = v.GetString();
                }
            } else {
                result.warnings.push_back("CZML: invalid availability interval ignored.");
            }
        };
        if (availability.IsArray()) {
            for (const Value& v : availability.GetArray()) {
                add(v);
            }
        } else {
            add(availability);
        }
    }

    void applyTimedPosition(Entity& e, const Value& posValue) {
        Sampled& s = sampled[e.id];
        std::vector<const Value*> objects;
        if (posValue.IsArray()) {
            for (const Value& v : posValue.GetArray()) {
                objects.push_back(&v);
            }
        } else {
            objects.push_back(&posValue);
        }
        for (const Value* obj : objects) {
            if (!obj->IsObject()) {
                continue;
            }
            std::string epochText;
            if (!readTimedPositions(*obj, defaultEpoch(), s.samples, epochText, result.warnings)) {
                // Constant position.
                std::vector<LonLatHeight> values;
                if (positionsOf(*obj, values) && !values.empty()) {
                    e.position.value = values.front();
                }
                continue;
            }
            if (e.position.epoch.empty()) {
                e.position.epoch = epochText;
            }
            const std::string algo = stringOf(member(*obj, "interpolationAlgorithm"));
            s.algorithm = algo == "LAGRANGE" ? InterpolationAlgorithm::Lagrange
                          : algo == "HERMITE" ? InterpolationAlgorithm::Hermite
                                              : InterpolationAlgorithm::Linear;
            e.position.interpolationAlgorithm = algo.empty() ? "LINEAR" : algo;
            s.degree = static_cast<int>(numberOf(member(*obj, "interpolationDegree"), 1.0));
            e.position.interpolationDegree = s.degree;
            s.before = extrapolationOf(member(*obj, "backwardExtrapolationType"), s.before);
            s.after  = extrapolationOf(member(*obj, "forwardExtrapolationType"), s.after);
            s.beforeDuration = numberOf(member(*obj, "backwardExtrapolationDuration"), s.beforeDuration);
            s.afterDuration  = numberOf(member(*obj, "forwardExtrapolationDuration"), s.afterDuration);
        }
    }

    // Builds Entity::positionProperty / position.samples from what was read.
    void finishPositions() {
        for (auto& [id, s] : sampled) {
            if (s.samples.empty()) {
                continue;
            }
            Entity& e = result.entities[index.at(id)];
            std::stable_sort(s.samples.begin(), s.samples.end(),
                             [](const TimedPosition& a, const TimedPosition& b) { return a.time < b.time; });
            auto property = std::make_shared<SampledPositionProperty>(PositionSpace::Ecef);
            for (const TimedPosition& p : s.samples) {
                if (p.velocity) {
                    property->addSampleEcef(p.time, p.ecef, *p.velocity);
                } else {
                    property->addSampleEcef(p.time, p.ecef);
                }
            }
            property->setInterpolation(s.algorithm, s.degree);
            property->setExtrapolation(s.before, s.after);
            property->setExtrapolationDuration(s.beforeDuration, s.afterDuration);
            property->setAvailability(e.availabilityIntervals);
            e.positionProperty = std::move(property);

            e.position.value = s.samples.front().llh;
            const JulianDate base = s.samples.front().time;
            e.position.samples.clear();
            for (const TimedPosition& p : s.samples) {
                e.position.samples.push_back({p.time.secondsDifference(base), p.llh});
            }
            if (e.position.epoch.empty()) {
                e.position.epoch = base.toIso8601(3);
            }
            if (e.position.interpolationAlgorithm.empty()) {
                e.position.interpolationAlgorithm = "LINEAR";
            }
        }
    }

    void applyOrientation(Entity& e, const Value& orientation) {
        const Value* o = firstInterval(&orientation);
        if (!o || !o->IsObject()) {
            return;
        }
        if (const Value* ref = member(*o, "velocityReference")) {
            std::string target = stringOf(ref);
            if (!target.empty() && target[0] == '#') {
                target.erase(0, 1);
            }
            const std::string id = target.substr(0, target.find('/'));
            if (!id.empty() && id != e.id) {
                result.warnings.push_back("CZML: velocityReference to another entity ('" + id + "') uses this entity's own path.");
            }
            OrientationGraphics g;
            g.source      = OrientationGraphics::Source::VelocityReference;
            e.orientation = std::move(g);
            return;
        }
        const Value* q = member(*o, "unitQuaternion");
        if (!q || !q->IsArray() || q->Empty()) {
            return;
        }
        auto property = std::make_shared<SampledQuaternionProperty>();
        const std::optional<JulianDate> epoch = timeOf(member(*o, "epoch"));
        const bool tagged = epoch.has_value() || (*q)[0].IsString();
        const size_t stride = tagged ? 5 : 4;
        for (size_t i = 0; i + stride <= q->Size(); i += stride) {
            JulianDate time = defaultEpoch();
            size_t first    = i;
            if (tagged) {
                const Value& t = (*q)[static_cast<rapidjson::SizeType>(i)];
                if (t.IsString()) {
                    const auto parsed = JulianDate::parseIso8601(t.GetString());
                    if (!parsed) {
                        continue;
                    }
                    time = *parsed;
                } else if (t.IsNumber()) {
                    time = epoch.value_or(defaultEpoch()).addSeconds(t.GetDouble());
                } else {
                    continue;
                }
                ++first;
            }
            double c[4];
            bool good = true;
            for (size_t j = 0; j < 4; ++j) {
                const Value& n = (*q)[static_cast<rapidjson::SizeType>(first + j)];
                good &= n.IsNumber();
                c[j] = n.IsNumber() ? n.GetDouble() : 0.0;
            }
            if (!good || (c[0] == 0 && c[1] == 0 && c[2] == 0 && c[3] == 0)) {
                continue;
            }
            property->addSample(time, glm::dquat(c[3], c[0], c[1], c[2])); // CZML is x, y, z, w
        }
        if (property->size() > 0) {
            OrientationGraphics g;
            g.source      = OrientationGraphics::Source::Sampled;
            g.sampled     = std::move(property);
            e.orientation = std::move(g);
        }
    }

    void applyPath(Entity& e, const Value& packet) {
        const Value* v = firstInterval(&packet);
        if (!v || !v->IsObject()) {
            return;
        }
        if (!boolOf(member(*v, "show"), true)) {
            e.path.reset();
            return;
        }
        PathGraphics path = e.path.value_or(PathGraphics{});
        if (member(*v, "leadTime")) {
            path.leadTimeSeconds = numberOf(member(*v, "leadTime"), 0.0);
        }
        if (member(*v, "trailTime")) {
            path.trailTimeSeconds = numberOf(member(*v, "trailTime"), 0.0);
        }
        path.resolutionSeconds = std::max(0.01, numberOf(member(*v, "resolution"), path.resolutionSeconds));
        path.widthPixels       = static_cast<float>(numberOf(member(*v, "width"), path.widthPixels));
        const Material m       = materialOf(member(*v, "material"));
        if (m.found) {
            path.color = m.color;
        }
        if (m.lineStyle == LineStyle::Glow) {
            path.style     = LineStyle::Glow;
            path.glowPower = m.glowPower * 4.0f;
        }
        e.path = path;
    }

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
            applyAvailability(e, *a);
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

        if (const Value* pos = member(packet, "position")) {
            applyTimedPosition(e, *pos);
        }
        if (const Value* o = member(packet, "orientation")) {
            applyOrientation(e, *o);
        }
        if (const Value* p = member(packet, "path")) {
            applyPath(e, *p);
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
            if (const Value* clock = member(packet, "clock"); clock && clock->IsObject()) {
                loader.applyClock(*clock);
            }
            continue;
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
    loader.finishPositions();
    return result;
}

} // namespace cesium_bgfx
