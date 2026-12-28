#pragma once

#include <cesium_bgfx/Export.h>

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cesium_bgfx {

// Entities are plain data (no bgfx, no windowing). The viewer turns them into
// GPU resources on its render thread; see EntityManager and GlobeViewer.

using EntityId = std::string;

// Geodetic position on WGS84: degrees and metres.
struct LonLatHeight {
    double lonDeg = 0.0;
    double latDeg = 0.0;
    double heightMeters = 0.0;
};

// How the height of a position is interpreted.
enum class HeightMode {
    // Height above the WGS84 ellipsoid.
    Absolute,
    // Height is ignored: the geometry is draped onto the loaded terrain / 3D
    // Tiles (sampled from the rendered tiles; it follows them as they refine).
    ClampToGround,
    // Height is added to the height of the loaded terrain / 3D Tiles below.
    RelativeToGround,
};

// RGBA in [0, 1] (not premultiplied).
struct Color {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;

    constexpr Color() = default;
    constexpr Color(float red, float green, float blue, float alpha = 1.0f) : r(red), g(green), b(blue), a(alpha) {}

    glm::vec4 vec() const { return glm::vec4(r, g, b, a); }
    constexpr bool operator==(const Color&) const = default;
};

// A value that is either constant or sampled over time. Phase 3 only reads
// `value`; the loaders fill `samples` (CZML "cartographicDegrees" with
// "epoch") so that a clock and interpolation can use them later without a
// change of the data model.
template <typename T>
struct Property {
    struct Sample {
        double seconds = 0.0; // since `epoch`
        T value{};
    };

    T value{}; // the constant value, or the first sample
    std::vector<Sample> samples;
    std::string epoch;                 // ISO 8601 as written in the source
    std::string interpolationAlgorithm; // "LINEAR", "LAGRANGE", "HERMITE", ...
    int interpolationDegree = 1;

    bool isSampled() const noexcept { return !samples.empty(); }
};

enum class HorizontalAnchor { Left, Center, Right };
enum class VerticalAnchor { Top, Center, Bottom, Baseline };

// Size multiplier that varies linearly with the distance to the camera
// (clamped outside [near, far]).
struct ScaleByDistance {
    double nearMeters = 1.0e3;
    double nearScale = 1.0;
    double farMeters = 1.0e7;
    double farScale = 0.3;

    double evaluate(double distanceMeters) const noexcept {
        if (farMeters <= nearMeters) {
            return nearScale;
        }
        double t = (distanceMeters - nearMeters) / (farMeters - nearMeters);
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        return nearScale + (farScale - nearScale) * t;
    }
};

enum class LineStyle { Solid, Dashed, Glow };

struct PolylineGraphics {
    std::vector<LonLatHeight> positions;
    HeightMode heightMode = HeightMode::Absolute;
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    float widthPixels = 2.0f;
    float opacity = 1.0f; // multiplies color.a
    LineStyle style = LineStyle::Solid;
    float dashLengthPixels = 12.0f; // length of a dash; the gap has the same length
    float glowPower = 1.0f;         // Glow: how far the glow reaches (1 = twice the width)
    bool closed = false;            // connect the last position to the first
};

struct PolygonGraphics {
    // rings[0] is the outer boundary; further rings are holes. Rings need not
    // repeat their first position.
    std::vector<std::vector<LonLatHeight>> rings;
    HeightMode heightMode = HeightMode::Absolute;
    bool fill = true;
    Color fillColor{1.0f, 1.0f, 1.0f, 0.5f};
    bool outline = true;
    Color outlineColor{1.0f, 1.0f, 1.0f, 1.0f};
    float outlineWidthPixels = 1.5f;
    float opacity = 1.0f; // multiplies the alpha of fill and outline
};

struct BillboardGraphics {
    // "builtin:circle", "builtin:pin", "builtin:square", a path to an image
    // file (PNG, JPEG, ...), or a "data:image/...;base64," URI. Anything else
    // (for example an http URL) falls back to "builtin:pin".
    std::string image = "builtin:pin";
    Color color{1.0f, 1.0f, 1.0f, 1.0f}; // tint
    float scale = 1.0f;
    // On-screen size at scale 1; 0 = the image's own size.
    float widthPixels = 0.0f;
    float heightPixels = 0.0f;
    HorizontalAnchor horizontal = HorizontalAnchor::Center;
    VerticalAnchor vertical = VerticalAnchor::Center;
    glm::vec2 pixelOffset{0.0f, 0.0f}; // right, up
    HeightMode heightMode = HeightMode::Absolute;
    std::optional<ScaleByDistance> scaleByDistance;
    // Hide this billboard when it would overlap a nearer one.
    bool declutter = false;
};

struct LabelGraphics {
    std::string text;
    Color color{1.0f, 1.0f, 1.0f, 1.0f};
    Color outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    float outlineWidth = 2.0f; // pixels at the default font size
    float fontSizePixels = 16.0f;
    HorizontalAnchor horizontal = HorizontalAnchor::Left;
    VerticalAnchor vertical = VerticalAnchor::Center;
    glm::vec2 pixelOffset{8.0f, 0.0f};
    HeightMode heightMode = HeightMode::Absolute;
    std::optional<ScaleByDistance> scaleByDistance;
    // Hide this label when it would overlap a nearer one.
    bool declutter = true;
};

struct ModelGraphics {
    std::string uri; // path to a .glb / self-contained .gltf
    float scale = 1.0f;
    // At 0 heading the model's forward axis (+Z in glTF) points north; positive
    // heading turns clockwise seen from above, positive pitch raises the nose,
    // positive roll lowers the right side. Degrees.
    double headingDeg = 0.0;
    double pitchDeg = 0.0;
    double rollDeg = 0.0;
    HeightMode heightMode = HeightMode::Absolute;
};

struct Entity {
    EntityId id;                 // empty: assigned by EntityManager::addEntity
    std::string name;
    std::string description;
    std::string layer;           // vector source this entity came from, or empty
    std::string parent;          // enclosing folder / entity id, or empty (KML Folder, CZML parent)
    std::string availability;    // CZML interval string; informational until a clock exists
    bool show = true;
    // Key / value pairs returned by picking (GeoJSON properties, KML
    // ExtendedData, ...).
    std::vector<std::pair<std::string, std::string>> properties;

    // Anchor for billboard, label and model.
    Property<LonLatHeight> position;

    std::optional<PolylineGraphics> polyline;
    std::optional<PolygonGraphics> polygon;
    std::optional<BillboardGraphics> billboard;
    std::optional<LabelGraphics> label;
    std::optional<ModelGraphics> model;
};

} // namespace cesium_bgfx
