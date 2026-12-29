#pragma once

#include <cesium_bgfx/Export.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cesium_bgfx {

// ---------------------------------------------------------------------------
// 3D Tiles Styling Language (the subset CesiumJS documents for
// Cesium3DTileStyle): a typed value, an expression parser / evaluator and the
// style object with `color`, `show`, `pointSize`, `defines`, `meta` and
// `conditions`. No GPU or tileset needed; the viewer evaluates a style once per
// feature and uploads the results as a lookup texture.
// ---------------------------------------------------------------------------

struct CESIUM_BGFX_API StyleRegExp {
    std::string pattern;
    std::string flags; // 'i' (ignore case) is the only one that changes matching
};

// A value of the styling language. Colors are RGBA in [0, 1].
class CESIUM_BGFX_API StyleValue {
public:
    enum class Type : uint8_t { Undefined, Null, Boolean, Number, String, Vec2, Vec3, Vec4, Color, RegExp };

    StyleValue() = default; // undefined

    static StyleValue null();
    static StyleValue boolean(bool value);
    static StyleValue number(double value);
    static StyleValue string(std::string value);
    static StyleValue vec2(double x, double y);
    static StyleValue vec3(double x, double y, double z);
    static StyleValue vec4(double x, double y, double z, double w);
    static StyleValue color(double r, double g, double b, double a = 1.0);
    static StyleValue regExp(std::string pattern, std::string flags = {});

    Type type() const noexcept { return _type; }
    bool isUndefined() const noexcept { return _type == Type::Undefined; }
    bool isNumber() const noexcept { return _type == Type::Number; }
    bool isBoolean() const noexcept { return _type == Type::Boolean; }
    bool isString() const noexcept { return _type == Type::String; }
    bool isColor() const noexcept { return _type == Type::Color; }
    bool isRegExp() const noexcept { return _type == Type::RegExp; }
    // Vec2, Vec3, Vec4 or Color.
    bool isVector() const noexcept { return componentCount() > 0; }
    // 2, 3 or 4 for vectors and colors, else 0.
    int componentCount() const noexcept;

    bool asBool() const noexcept { return _bool; }
    double asNumber() const noexcept { return _v[0]; }
    const std::string& asString() const noexcept { return _str; }
    double component(int i) const noexcept { return _v[static_cast<size_t>(i)]; }
    const std::array<double, 4>& components() const noexcept { return _v; }
    StyleRegExp asRegExp() const { return {_str, _flags}; }

    // The value as JavaScript's String() would show it.
    std::string toString() const;

    // Strict equality: same type and same contents.
    bool operator==(const StyleValue& other) const;
    bool operator!=(const StyleValue& other) const { return !(*this == other); }

private:
    Type _type = Type::Undefined;
    bool _bool = false;
    std::array<double, 4> _v{0.0, 0.0, 0.0, 0.0};
    std::string _str;
    std::string _flags;
};

// Parses a CSS color: a name ("red"), "#rgb", "#rgba", "#rrggbb", "#rrggbbaa",
// "rgb(...)", "rgba(...)", "hsl(...)" or "hsla(...)".
CESIUM_BGFX_API std::optional<StyleValue> parseCssColor(std::string_view text);

// Finds the value of a property of the feature being styled. Returns an
// undefined value when the feature has no such property. `name` is what is
// written between `${` and `}`, e.g. "Height" or "address.city".
using StylePropertyLookup = std::function<StyleValue(std::string_view name)>;

struct StyleExpressionNode;
struct StyleDefineTable;

// A parsed expression such as "${Height} > 20 && regExp('^A').test(${Name})".
class CESIUM_BGFX_API StyleExpression {
public:
    StyleExpression() = default;

    // `defines` maps a variable name to the expression it stands for (`${Area}`
    // is then replaced by it); pass the ones the style declares.
    static std::optional<StyleExpression> parse(std::string_view text, std::string* error = nullptr,
                                                const std::map<std::string, std::string>& defines = {});

    bool valid() const noexcept { return static_cast<bool>(_root); }
    const std::string& source() const noexcept { return _source; }

    // Evaluates the expression for one feature. Errors (a type mismatch, a
    // missing property) give an undefined value.
    StyleValue evaluate(const StylePropertyLookup& lookup) const;

    // True if the expression refers to no feature property and no define.
    bool isConstant() const noexcept { return _constant; }

private:
    friend class Cesium3DTileStyle;
    std::shared_ptr<const StyleExpressionNode> _root;
    std::shared_ptr<const StyleDefineTable> _defines;
    std::string _source;
    bool _constant = false;
};

// How `color` combines with the colour of the content (CesiumJS: Cesium3DTileColorBlendMode).
enum class StyleColorBlendMode : uint8_t {
    Highlight, // multiply (the default)
    Replace,   // the style colour replaces it
    Mix,       // lerp by `colorBlendAmount`
};

// The result of styling one feature, ready for the shader.
struct StyleResult {
    // Straight RGBA in [0, 1]. Multiplied with, replaces or mixes into the content's colour.
    std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    bool show = true;
    // Point size in pixels; <= 0 keeps the point cloud's default.
    float pointSize = 0.0f;
};

// A style as described by the `style` object of CesiumJS. Load it from JSON:
//
//   {
//     "defines": { "Area": "${Height} * ${Width}" },
//     "color": { "conditions": [ ["${Area} > 100", "color('red')"], ["true", "rgb(255,255,255)"] ] },
//     "show": "${Height} > 0",
//     "pointSize": "${Intensity} * 4"
//   }
//
// `color`, `show` and `pointSize` may each be a string expression, a number /
// boolean, or an object with `conditions`.
class CESIUM_BGFX_API Cesium3DTileStyle {
public:
    Cesium3DTileStyle() = default;

    // Returns nothing (and fills `error`) if the JSON or any expression is invalid.
    static std::optional<Cesium3DTileStyle> fromJson(std::string_view json, std::string* error = nullptr);

    // Programmatic construction: each argument is an expression (empty = unset).
    static std::optional<Cesium3DTileStyle> fromExpressions(std::string_view color, std::string_view show = {},
                                                            std::string_view pointSize = {},
                                                            std::string* error = nullptr);

    bool hasColor() const noexcept { return _color.has_value(); }
    bool hasShow() const noexcept { return _show.has_value(); }
    bool hasPointSize() const noexcept { return _pointSize.has_value(); }
    // Whether the style needs per-point sizes at all.
    bool empty() const noexcept { return !hasColor() && !hasShow() && !hasPointSize(); }

    // Free-form `meta` values (expressions evaluated with no feature), by name.
    StyleValue meta(const std::string& name) const;

    // The three properties for one feature. An unset or undefined property keeps
    // its default: white, shown, default point size.
    StyleValue evaluateColor(const StylePropertyLookup& lookup) const;
    bool evaluateShow(const StylePropertyLookup& lookup) const;
    std::optional<double> evaluatePointSize(const StylePropertyLookup& lookup) const;
    StyleResult evaluate(const StylePropertyLookup& lookup) const;

    StyleColorBlendMode colorBlendMode = StyleColorBlendMode::Highlight;
    float colorBlendAmount = 0.5f;

    // True if two styles were parsed from the same JSON, so the viewer can skip re-evaluation.
    bool sameSource(const Cesium3DTileStyle& other) const noexcept { return _sourceKey == other._sourceKey; }

private:
    // One property: a single expression or an ordered list of (condition, result).
    struct Property {
        std::optional<StyleExpression> expression;
        std::vector<std::pair<StyleExpression, StyleExpression>> conditions;
        StyleValue evaluate(const StylePropertyLookup& lookup) const;
    };

    std::optional<Property> _color;
    std::optional<Property> _show;
    std::optional<Property> _pointSize;
    std::map<std::string, StyleExpression> _meta;
    std::string _sourceKey;
};

// Evaluates a style for features 0..featureCount-1. Returns featureCount + 1
// results: [0] is for geometry that belongs to no feature (evaluated with no
// properties), [i + 1] for feature i. `propertiesOf(i)` returns the property
// lookup of feature i. A null `style` gives the default result for all.
CESIUM_BGFX_API std::vector<StyleResult>
evaluateStyleForFeatures(const Cesium3DTileStyle* style, size_t featureCount,
                         const std::function<StylePropertyLookup(size_t feature)>& propertiesOf);

// Layout of the per-feature style lookup texture the tile shader reads: an
// RGBA32F texture `kWidth` texels wide. Cell c occupies two horizontally
// adjacent texels: (r, g, b, a) = colour with a = 0 for hidden features, and
// (pointSize, blendMode, blendAmount, 1). Cell 0 is the "no feature" cell, so a
// vertex's cell is featureId + 1.
struct CESIUM_BGFX_API StyleLookupLayout {
    static constexpr uint32_t kWidth = 2048;
    static constexpr uint32_t kFeaturesPerRow = kWidth / 2;
    static uint32_t rowsFor(size_t cellCount) noexcept {
        return static_cast<uint32_t>((cellCount + kFeaturesPerRow - 1) / kFeaturesPerRow);
    }
};

// Packs the results of evaluateStyleForFeatures() into the texture layout above. Returns kWidth * rows * 4 floats.
CESIUM_BGFX_API std::vector<float> packStyleLookup(const std::vector<StyleResult>& cells,
                                                   StyleColorBlendMode mode, float blendAmount,
                                                   uint32_t* outRows = nullptr);

} // namespace cesium_bgfx
