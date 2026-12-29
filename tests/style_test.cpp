// 3D Tiles styling language: parsing, evaluation, conditions, colours, JSON styles
// and the per-feature lookup texture. No GPU.
#include <cesium_bgfx/Cesium3DTileStyle.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

using namespace cesium_bgfx;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

using Props = std::map<std::string, StyleValue, std::less<>>;

StylePropertyLookup lookupOf(const Props& props) {
    return [&props](std::string_view name) {
        const auto it = props.find(name);
        return it == props.end() ? StyleValue() : it->second;
    };
}

StyleValue eval(const std::string& text, const Props& props = {},
                const std::map<std::string, std::string>& defines = {}) {
    std::string error;
    const auto e = StyleExpression::parse(text, &error, defines);
    if (!e) {
        std::fprintf(stderr, "parse error for '%s': %s\n", text.c_str(), error.c_str());
        ++failures;
        return {};
    }
    return e->evaluate(lookupOf(props));
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) < eps; }

bool nearColor(const StyleValue& v, double r, double g, double b, double a = 1.0, double eps = 1e-6) {
    return v.isColor() && near(v.component(0), r, eps) && near(v.component(1), g, eps) &&
           near(v.component(2), b, eps) && near(v.component(3), a, eps);
}

bool parses(const std::string& text) { return StyleExpression::parse(text).has_value(); }

} // namespace

int main() {
    // --- literals and arithmetic ------------------------------------------------
    check(eval("1 + 2 * 3").asNumber() == 7.0, "precedence of * over +");
    check(eval("(1 + 2) * 3").asNumber() == 9.0, "parentheses");
    check(eval("10 % 4").asNumber() == 2.0, "modulo");
    check(eval("-3 + 5").asNumber() == 2.0, "unary minus");
    check(eval("2.5e1").asNumber() == 25.0, "exponent literal");
    check(eval(".5 + .25").asNumber() == 0.75, "leading-dot literal");
    check(eval("'a' + 'b'").asString() == "ab", "string concatenation");
    check(eval("'n=' + 3").asString() == "n=3", "string + number");
    check(eval("true").asBool(), "true literal");
    check(eval("null").type() == StyleValue::Type::Null, "null literal");
    check(eval("undefined").isUndefined(), "undefined literal");
    check(std::isnan(eval("NaN").asNumber()), "NaN literal");
    check(std::isinf(eval("Infinity").asNumber()), "Infinity literal");
    check(near(eval("Math.PI").asNumber(), 3.14159265358979), "Math.PI");

    // --- properties ----------------------------------------------------------
    const Props building = {{"Height", StyleValue::number(120.0)},
                            {"Name", StyleValue::string("Alpha Tower")},
                            {"Floors", StyleValue::number(30)},
                            {"Open", StyleValue::boolean(true)},
                            {"address.city", StyleValue::string("Paris")}};
    check(eval("${Height} / ${Floors}", building).asNumber() == 4.0, "property arithmetic");
    check(eval("${Height} > 100 && ${Open}", building).asBool(), "boolean logic and");
    check(!eval("${Height} < 100 || !${Open}", building).asBool(), "boolean logic or / not");
    check(eval("${Missing}", building).isUndefined(), "missing property is undefined");
    check(eval("${Missing} + 1", building).isUndefined(), "arithmetic on undefined stays undefined");
    check(!eval("${Missing} > 1", building).asBool(), "comparison with undefined is false");
    check(eval("${address.city}", building).asString() == "Paris", "dotted property name");
    check(eval("${feature['Name']}", building).asString() == "Alpha Tower", "feature['name'] spelling");
    check(eval("'Name: ${Name}!'", building).asString() == "Name: Alpha Tower!", "placeholders inside strings");
    check(eval("${Height} > 100 ? 'tall' : 'short'", building).asString() == "tall", "ternary");
    check(eval("${Height} == 120", building).asBool(), "equality");
    check(eval("${Height} === 120", building).asBool(), "strict equality");
    check(!eval("${Height} != 120", building).asBool(), "inequality");
    check(!eval("${Height} == '120'", building).asBool(), "no type coercion in ==");

    // --- regular expressions -----------------------------------------------------
    check(eval("regExp('^Alpha').test(${Name})", building).asBool(), "regExp.test");
    check(eval("regExp('tower', 'i').test(${Name})", building).asBool(), "regExp ignore-case flag");
    check(!eval("regExp('tower').test(${Name})", building).asBool(), "regExp is case sensitive by default");
    check(eval("regExp('^Alpha') =~ ${Name}", building).asBool(), "=~ operator");
    check(eval("${Name} =~ regExp('Tower')", building).asBool(), "=~ with the string first");
    check(eval("regExp('^Beta') !~ ${Name}", building).asBool(), "!~ operator");
    check(eval("regExp('(\\\\w+) Tower').exec(${Name})", building).asString() == "Alpha", "regExp.exec captures");
    check(eval("regExp('x').exec(${Name})", building).type() == StyleValue::Type::Null, "exec without a match is null");

    // --- colours ------------------------------------------------------------------
    check(nearColor(eval("color('red')"), 1, 0, 0), "color('red')");
    check(nearColor(eval("color('#00ff00')"), 0, 1, 0), "color('#00ff00')");
    check(nearColor(eval("color('#0f0')"), 0, 1, 0), "color('#0f0')");
    check(nearColor(eval("color('#0000ff80')"), 0, 0, 1, 128.0 / 255.0), "color('#rrggbbaa')");
    check(nearColor(eval("color('blue', 0.5)"), 0, 0, 1, 0.5), "color with alpha");
    check(nearColor(eval("color('rgb(255, 0, 0)')"), 1, 0, 0), "color('rgb(...)')");
    check(!eval("color('notacolor')").isColor(), "unknown colour name is undefined");
    check(nearColor(eval("rgb(255, 128, 0)"), 1, 128.0 / 255.0, 0), "rgb()");
    check(nearColor(eval("rgba(0, 0, 255, 0.25)"), 0, 0, 1, 0.25), "rgba()");
    check(nearColor(eval("hsl(0.0, 1.0, 0.5)"), 1, 0, 0), "hsl() red");
    check(nearColor(eval("hsl(1.0 / 3.0, 1.0, 0.5)"), 0, 1, 0, 1.0, 1e-6), "hsl() green");
    check(nearColor(eval("hsla(2.0 / 3.0, 1.0, 0.5, 0.5)"), 0, 0, 1, 0.5, 1e-6), "hsla()");
    check(nearColor(eval("hsl(0.5, 0.0, 0.25)"), 0.25, 0.25, 0.25), "hsl() with no saturation is grey");
    check(nearColor(eval("color('red') * 0.5"), 0.5, 0, 0, 0.5), "color * number scales every channel");
    check(nearColor(eval("color('red') + color('blue')"), 1, 0, 1, 2.0), "color + color adds every channel");
    check(nearColor(eval("mix(color('red'), color('blue'), 0.25)"), 0.75, 0, 0.25), "mix() of colours");
    check(near(eval("color('#ff8000').g").asNumber(), 128.0 / 255.0, 1e-9), "colour channel swizzle");
    check(eval("color('red') == color('red')").asBool(), "colour equality");

    // --- vectors ---------------------------------------------------------------------
    check(eval("vec3(1, 2, 3)").type() == StyleValue::Type::Vec3, "vec3 type");
    check(eval("vec4(1.0)").component(3) == 1.0, "vec4 splat");
    check(eval("vec3(vec2(1, 2), 3)").component(2) == 3.0, "vec3 from vec2 + number");
    check(eval("[1, 2, 3]").type() == StyleValue::Type::Vec3, "array literal is a vector");
    check(near(eval("length(vec3(2, 3, 6))").asNumber(), 7.0), "length");
    check(near(eval("dot(vec3(1, 2, 3), vec3(4, 5, 6))").asNumber(), 32.0), "dot");
    check(eval("cross(vec3(1, 0, 0), vec3(0, 1, 0))") == StyleValue::vec3(0, 0, 1), "cross");
    check(near(eval("distance(vec2(0, 0), vec2(3, 4))").asNumber(), 5.0), "distance");
    check(near(eval("normalize(vec2(0, 5)).y").asNumber(), 1.0), "normalize and swizzle");
    check(eval("vec3(1, 2, 3) + vec3(1, 1, 1)") == StyleValue::vec3(2, 3, 4), "vec + vec");
    check(eval("vec3(1, 2, 3) * 2") == StyleValue::vec3(2, 4, 6), "vec * number");
    check(eval("2 * vec2(1, 2)") == StyleValue::vec2(2, 4), "number * vec");
    check(eval("vec3(1, 2, 3).zyx") == StyleValue::vec3(3, 2, 1), "multi-component swizzle");
    check(eval("vec4(1, 2, 3, 4)[2]").asNumber() == 3.0, "vector index");
    check(eval("vec2(1, 2) + vec3(1, 2, 3)").isUndefined(), "mismatched vector sizes are undefined");
    check(eval("vec2(1, 2) == vec2(1, 2)").asBool(), "vector equality");

    // --- math --------------------------------------------------------------------------
    check(eval("abs(-4)").asNumber() == 4.0, "abs");
    check(eval("sqrt(16)").asNumber() == 4.0, "sqrt");
    check(near(eval("sin(Math.PI / 2)").asNumber(), 1.0), "sin");
    check(near(eval("degrees(Math.PI)").asNumber(), 180.0), "degrees");
    check(near(eval("radians(180)").asNumber(), 3.14159265358979), "radians");
    check(eval("floor(2.7)").asNumber() == 2.0, "floor");
    check(eval("ceil(2.1)").asNumber() == 3.0, "ceil");
    check(eval("round(2.5)").asNumber() == 3.0, "round");
    check(near(eval("fract(2.75)").asNumber(), 0.75), "fract");
    check(eval("pow(2, 10)").asNumber() == 1024.0, "pow");
    check(eval("min(3, 7)").asNumber() == 3.0, "min");
    check(eval("max(3, 7)").asNumber() == 7.0, "max");
    check(eval("clamp(15, 0, 10)").asNumber() == 10.0, "clamp");
    check(near(eval("mix(10, 20, 0.25)").asNumber(), 12.5), "mix");
    check(eval("sign(-9)").asNumber() == -1.0, "sign");
    check(near(eval("atan2(1, 1)").asNumber(), 0.78539816339), "atan2");
    check(eval("Math.sqrt(9)").asNumber() == 3.0, "Math.-prefixed call");
    check(eval("abs(vec2(-1, 2))") == StyleValue::vec2(1, 2), "abs on vectors");
    check(eval("isNaN(0 / 0)").asBool(), "isNaN");
    check(eval("isFinite(1)").asBool(), "isFinite");
    check(eval("Number('12.5')").asNumber() == 12.5, "Number()");
    check(eval("Boolean(0)").asBool() == false, "Boolean()");
    check(eval("String(12)").asString() == "12", "String()");
    check(eval("(12).toString()").asString() == "12", "toString()");

    // --- defines ----------------------------------------------------------------------
    const Props sizes = {{"Height", StyleValue::number(10)}, {"Width", StyleValue::number(5)}};
    check(eval("${Area} > 40", sizes, {{"Area", "${Height} * ${Width}"}}).asBool(), "defines");
    check(eval("${Double} + 1", sizes, {{"Double", "${Area} * 2"}, {"Area", "${Height} * ${Width}"}}).asNumber() == 101.0,
          "defines that use defines");
    check(eval("${Loop}", sizes, {{"Loop", "${Loop}"}}).isUndefined(), "a self-referencing define does not hang");

    // --- parse errors ---------------------------------------------------------------
    check(!parses("1 +"), "dangling operator");
    check(!parses("(1 + 2"), "missing parenthesis");
    check(!parses("${Height"), "unterminated ${");
    check(!parses("'abc"), "unterminated string");
    check(!parses("foo"), "unknown identifier");
    check(!parses("1 2"), "two numbers in a row");
    check(!parses("1 @ 2"), "unexpected character");
    check(!parses("[1]"), "one-element array");
    check(parses("${a} ? ${b} : ${c} ? 1 : 2"), "nested ternary");
    check(StyleExpression::parse("1 + 2")->isConstant(), "constant expression");
    check(!StyleExpression::parse("${a}")->isConstant(), "property expression is not constant");
    {
        std::string deep(300, '(');
        check(!parses(deep + "1" + std::string(300, ')')), "absurd nesting is rejected, not a stack overflow");
    }

    // --- Cesium3DTileStyle from JSON ------------------------------------------------
    {
        const char* json = R"J({
            "defines": { "Area": "${Height} * ${Width}" },
            "color": { "conditions": [
                ["${Area} > 1000", "color('red')"],
                ["${Area} > 100", "color('orange')"],
                ["true", "rgb(255, 255, 255)"]
            ]},
            "show": "${Height} > 0",
            "pointSize": "${Area} / 100"
        })J";
        std::string error;
        const auto style = Cesium3DTileStyle::fromJson(json, &error);
        check(style.has_value(), "style parses: " + error);
        if (style) {
            check(style->hasColor() && style->hasShow() && style->hasPointSize(), "style has all three properties");
            const Props big = {{"Height", StyleValue::number(50)}, {"Width", StyleValue::number(30)}};
            const Props mid = {{"Height", StyleValue::number(20)}, {"Width", StyleValue::number(10)}};
            const Props small = {{"Height", StyleValue::number(2)}, {"Width", StyleValue::number(3)}};
            const Props flat = {{"Height", StyleValue::number(0)}, {"Width", StyleValue::number(3)}};
            check(nearColor(style->evaluateColor(lookupOf(big)), 1, 0, 0), "first matching condition wins");
            check(nearColor(style->evaluateColor(lookupOf(mid)), 1, 165.0 / 255.0, 0), "second condition");
            check(nearColor(style->evaluateColor(lookupOf(small)), 1, 1, 1), "fallthrough condition");
            check(style->evaluateShow(lookupOf(small)), "show true");
            check(!style->evaluateShow(lookupOf(flat)), "show false");
            check(near(*style->evaluatePointSize(lookupOf(big)), 15.0), "pointSize expression");
            const StyleResult r = style->evaluate(lookupOf(mid));
            check(near(r.color[0], 1.0) && r.show && near(r.pointSize, 2.0), "evaluate() combines the three");
        }
    }
    {
        // No condition matches: undefined falls back to the defaults.
        const auto style = Cesium3DTileStyle::fromJson(R"J({"color": {"conditions": [["${x} > 5", "color('red')"]]}})J");
        check(style.has_value(), "style without fallthrough parses");
        if (style) {
            const StyleResult r = style->evaluate(lookupOf({{"x", StyleValue::number(1)}}));
            check(r.color[0] == 1.0f && r.color[1] == 1.0f && r.color[2] == 1.0f && r.show, "no match keeps the defaults");
        }
    }
    {
        // Non-string JSON values.
        const auto style = Cesium3DTileStyle::fromJson(R"J({"show": false, "pointSize": 6, "color": "color('lime')"})J");
        check(style.has_value(), "scalar JSON values parse");
        if (style) {
            check(!style->evaluateShow({}), "show: false");
            check(near(*style->evaluatePointSize({}), 6.0), "pointSize: 6");
            check(nearColor(style->evaluateColor({}), 0, 1, 0), "constant colour");
        }
    }
    {
        const auto style = Cesium3DTileStyle::fromJson(R"J({"color": "vec4(1.0, 0.0, 0.0, 0.5)"})J");
        check(style && nearColor(style->evaluateColor({}), 1, 0, 0, 0.5), "a vec4 is a valid colour");
        const auto strStyle = Cesium3DTileStyle::fromJson(R"J({"color": "'#336699'"})J");
        check(strStyle && nearColor(strStyle->evaluateColor({}), 0x33 / 255.0, 0x66 / 255.0, 0x99 / 255.0),
              "a CSS colour string is a valid colour");
    }
    {
        std::string error;
        check(!Cesium3DTileStyle::fromJson("not json", &error), "invalid JSON is rejected");
        check(!Cesium3DTileStyle::fromJson(R"J({"color": "color("})J", &error), "broken JSON is rejected");
        check(!Cesium3DTileStyle::fromJson(R"J({"show": "${a} >"})J", &error) && !error.empty(), "bad expression reports an error");
        check(!Cesium3DTileStyle::fromJson(R"J({"color": {"conditions": [["true"]]}})J", &error), "a condition needs two parts");
        check(!Cesium3DTileStyle::fromJson(R"J({"color": {"nothing": 1}})J", &error), "an object needs conditions");
        check(!Cesium3DTileStyle::fromJson(R"J([1, 2])J", &error), "style must be an object");
    }
    {
        const auto style = Cesium3DTileStyle::fromJson(R"J({"meta": {"title": "'Hello'", "n": "1 + 1"}, "show": "true"})J");
        check(style && style->meta("title").asString() == "Hello" && style->meta("n").asNumber() == 2.0, "meta values");
        check(style && style->meta("nope").isUndefined(), "unknown meta is undefined");
    }
    {
        const auto a = Cesium3DTileStyle::fromExpressions("color('red')", "${h} > 1", "3");
        const auto b = Cesium3DTileStyle::fromExpressions("color('red')", "${h} > 1", "3");
        const auto c = Cesium3DTileStyle::fromExpressions("color('blue')");
        check(a && b && c && a->sameSource(*b) && !a->sameSource(*c), "sameSource compares the source text");
        check(!Cesium3DTileStyle::fromExpressions("color("), "fromExpressions reports bad expressions");
        check(Cesium3DTileStyle().empty(), "a default style is empty");
    }

    // --- per-feature evaluation and the lookup texture -----------------------------------
    {
        const auto style = Cesium3DTileStyle::fromJson(
            R"J({"color": "${h} > 10 ? color('red') : color('blue')", "show": "${h} != 7", "pointSize": "${h}"})J");
        check(style.has_value(), "LUT style parses");
        const std::vector<double> heights = {5, 15, 7};
        const auto cells = evaluateStyleForFeatures(&*style, heights.size(), [&](size_t i) -> StylePropertyLookup {
            return [h = heights[i]](std::string_view name) { return name == "h" ? StyleValue::number(h) : StyleValue(); };
        });
        check(cells.size() == 4, "one cell per feature plus the no-feature cell");
        check(cells[1].color[2] == 1.0f && cells[1].show, "feature 0 is blue and shown");
        check(cells[2].color[0] == 1.0f && cells[2].pointSize == 15.0f, "feature 1 is red with size 15");
        check(!cells[3].show, "feature 2 is hidden");
        check(cells[0].show, "the no-feature cell has default visibility");

        uint32_t rows = 0;
        const auto data = packStyleLookup(cells, StyleColorBlendMode::Replace, 0.25f, &rows);
        check(rows == 1 && data.size() == StyleLookupLayout::kWidth * 4, "one row holds a few cells");
        // Cell 2 = feature 1: texel pair 4 and 5.
        check(data[4 * 4 + 0] == 1.0f && data[4 * 4 + 3] == 1.0f, "packed colour and visibility");
        check(data[5 * 4 + 0] == 15.0f && data[5 * 4 + 1] == static_cast<float>(StyleColorBlendMode::Replace) &&
                  data[5 * 4 + 2] == 0.25f,
              "packed point size, blend mode and amount");
        check(data[6 * 4 + 3] == 0.0f, "hidden feature packs alpha 0");

        // More cells than fit a row spill onto the next one.
        std::vector<StyleResult> many(StyleLookupLayout::kFeaturesPerRow + 3);
        many.back().color = {0.0f, 1.0f, 0.0f, 1.0f};
        const auto big = packStyleLookup(many, StyleColorBlendMode::Highlight, 0.5f, &rows);
        check(rows == 2, "a second row is added");
        const size_t lastTexel = static_cast<size_t>(StyleLookupLayout::kWidth) * 1 + 2 * 2;
        check(big[lastTexel * 4 + 1] == 1.0f, "the last cell lands on row 1");

        const auto none = evaluateStyleForFeatures(nullptr, 2, {});
        check(none.size() == 3 && none[1].show && none[1].color[0] == 1.0f, "no style: defaults");
    }

    // --- CSS colours directly ----------------------------------------------------------
    check(parseCssColor("  Red ").has_value(), "CSS names ignore case and spaces");
    check(parseCssColor("transparent")->component(3) == 0.0, "transparent");
    check(nearColor(*parseCssColor("hsl(120, 100%, 50%)"), 0, 1, 0), "CSS hsl() in degrees and percent");
    check(nearColor(*parseCssColor("rgba(255, 0, 0, 50%)"), 1, 0, 0, 0.5), "CSS rgba() with a percent alpha");
    check(!parseCssColor("#12").has_value(), "bad hex length");
    check(!parseCssColor("#gg0000").has_value(), "bad hex digits");
    check(!parseCssColor("rgb(1, 2)").has_value(), "too few rgb components");

    if (failures == 0) {
        std::printf("style-test: all checks passed\n");
        return 0;
    }
    std::fprintf(stderr, "style-test: %d failure(s)\n", failures);
    return 1;
}
