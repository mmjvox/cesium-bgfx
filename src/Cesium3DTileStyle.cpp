#include <cesium_bgfx/Cesium3DTileStyle.h>

#include <rapidjson/document.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <regex>
#include <unordered_map>

namespace cesium_bgfx {

// ===========================================================================
// StyleValue
// ===========================================================================

StyleValue StyleValue::null() {
    StyleValue v;
    v._type = Type::Null;
    return v;
}
StyleValue StyleValue::boolean(bool value) {
    StyleValue v;
    v._type = Type::Boolean;
    v._bool = value;
    return v;
}
StyleValue StyleValue::number(double value) {
    StyleValue v;
    v._type = Type::Number;
    v._v[0] = value;
    return v;
}
StyleValue StyleValue::string(std::string value) {
    StyleValue v;
    v._type = Type::String;
    v._str = std::move(value);
    return v;
}
StyleValue StyleValue::vec2(double x, double y) {
    StyleValue v;
    v._type = Type::Vec2;
    v._v = {x, y, 0.0, 0.0};
    return v;
}
StyleValue StyleValue::vec3(double x, double y, double z) {
    StyleValue v;
    v._type = Type::Vec3;
    v._v = {x, y, z, 0.0};
    return v;
}
StyleValue StyleValue::vec4(double x, double y, double z, double w) {
    StyleValue v;
    v._type = Type::Vec4;
    v._v = {x, y, z, w};
    return v;
}
StyleValue StyleValue::color(double r, double g, double b, double a) {
    StyleValue v;
    v._type = Type::Color;
    v._v = {r, g, b, a};
    return v;
}
StyleValue StyleValue::regExp(std::string pattern, std::string flags) {
    StyleValue v;
    v._type = Type::RegExp;
    v._str = std::move(pattern);
    v._flags = std::move(flags);
    return v;
}

int StyleValue::componentCount() const noexcept {
    switch (_type) {
        case Type::Vec2: return 2;
        case Type::Vec3: return 3;
        case Type::Vec4:
        case Type::Color: return 4;
        default: return 0;
    }
}

namespace {

std::string formatNumber(double d) {
    if (std::isnan(d)) {
        return "NaN";
    }
    if (std::isinf(d)) {
        return d > 0 ? "Infinity" : "-Infinity";
    }
    char buf[64];
    if (d == std::floor(d) && std::fabs(d) < 1e15) {
        std::snprintf(buf, sizeof buf, "%.0f", d);
        return d == 0.0 ? "0" : buf;
    }
    std::snprintf(buf, sizeof buf, "%.15g", d);
    return buf;
}

} // namespace

std::string StyleValue::toString() const {
    switch (_type) {
        case Type::Undefined: return "undefined";
        case Type::Null: return "null";
        case Type::Boolean: return _bool ? "true" : "false";
        case Type::Number: return formatNumber(_v[0]);
        case Type::String: return _str;
        case Type::RegExp: return "/" + _str + "/" + _flags;
        case Type::Vec2:
        case Type::Vec3:
        case Type::Vec4:
        case Type::Color: {
            std::string out = _type == Type::Color ? "color(" : "vec" + std::to_string(componentCount()) + "(";
            for (int i = 0; i < componentCount(); ++i) {
                out += (i ? ", " : "") + formatNumber(_v[static_cast<size_t>(i)]);
            }
            return out + ")";
        }
    }
    return {};
}

bool StyleValue::operator==(const StyleValue& o) const {
    if (_type != o._type) {
        return false;
    }
    switch (_type) {
        case Type::Undefined:
        case Type::Null: return true;
        case Type::Boolean: return _bool == o._bool;
        case Type::Number: return _v[0] == o._v[0];
        case Type::String: return _str == o._str;
        case Type::RegExp: return _str == o._str && _flags == o._flags;
        default:
            for (int i = 0; i < componentCount(); ++i) {
                if (_v[static_cast<size_t>(i)] != o._v[static_cast<size_t>(i)]) {
                    return false;
                }
            }
            return true;
    }
}

// ===========================================================================
// CSS colors
// ===========================================================================

namespace {

struct NamedColor {
    const char* name;
    uint32_t rgb;
};

constexpr NamedColor kNamedColors[] = {
    {"aliceblue", 0xF0F8FF},   {"antiquewhite", 0xFAEBD7}, {"aqua", 0x00FFFF},        {"aquamarine", 0x7FFFD4},
    {"azure", 0xF0FFFF},       {"beige", 0xF5F5DC},        {"bisque", 0xFFE4C4},      {"black", 0x000000},
    {"blanchedalmond", 0xFFEBCD}, {"blue", 0x0000FF},      {"blueviolet", 0x8A2BE2},  {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887},   {"cadetblue", 0x5F9EA0},    {"chartreuse", 0x7FFF00},  {"chocolate", 0xD2691E},
    {"coral", 0xFF7F50},       {"cornflowerblue", 0x6495ED}, {"cornsilk", 0xFFF8DC},  {"crimson", 0xDC143C},
    {"cyan", 0x00FFFF},        {"darkblue", 0x00008B},     {"darkcyan", 0x008B8B},    {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9},    {"darkgreen", 0x006400},    {"darkgrey", 0xA9A9A9},    {"darkkhaki", 0xBDB76B},
    {"darkmagenta", 0x8B008B}, {"darkolivegreen", 0x556B2F}, {"darkorange", 0xFF8C00}, {"darkorchid", 0x9932CC},
    {"darkred", 0x8B0000},     {"darksalmon", 0xE9967A},   {"darkseagreen", 0x8FBC8F}, {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F}, {"darkturquoise", 0x00CED1}, {"darkviolet", 0x9400D3}, {"deeppink", 0xFF1493},
    {"deepskyblue", 0x00BFFF}, {"dimgray", 0x696969},      {"dimgrey", 0x696969},     {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222},   {"floralwhite", 0xFFFAF0},  {"forestgreen", 0x228B22}, {"fuchsia", 0xFF00FF},
    {"gainsboro", 0xDCDCDC},   {"ghostwhite", 0xF8F8FF},   {"gold", 0xFFD700},       {"goldenrod", 0xDAA520},
    {"gray", 0x808080},        {"green", 0x008000},        {"greenyellow", 0xADFF2F}, {"grey", 0x808080},
    {"honeydew", 0xF0FFF0},    {"hotpink", 0xFF69B4},      {"indianred", 0xCD5C5C},   {"indigo", 0x4B0082},
    {"ivory", 0xFFFFF0},       {"khaki", 0xF0E68C},        {"lavender", 0xE6E6FA},    {"lavenderblush", 0xFFF0F5},
    {"lawngreen", 0x7CFC00},   {"lemonchiffon", 0xFFFACD}, {"lightblue", 0xADD8E6},   {"lightcoral", 0xF08080},
    {"lightcyan", 0xE0FFFF},   {"lightgoldenrodyellow", 0xFAFAD2}, {"lightgray", 0xD3D3D3}, {"lightgreen", 0x90EE90},
    {"lightgrey", 0xD3D3D3},   {"lightpink", 0xFFB6C1},    {"lightsalmon", 0xFFA07A}, {"lightseagreen", 0x20B2AA},
    {"lightskyblue", 0x87CEFA}, {"lightslategray", 0x778899}, {"lightsteelblue", 0xB0C4DE}, {"lightyellow", 0xFFFFE0},
    {"lime", 0x00FF00},        {"limegreen", 0x32CD32},    {"linen", 0xFAF0E6},       {"magenta", 0xFF00FF},
    {"maroon", 0x800000},      {"mediumaquamarine", 0x66CDAA}, {"mediumblue", 0x0000CD}, {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB}, {"mediumseagreen", 0x3CB371}, {"mediumslateblue", 0x7B68EE}, {"mediumspringgreen", 0x00FA9A},
    {"mediumturquoise", 0x48D1CC}, {"mediumvioletred", 0xC71585}, {"midnightblue", 0x191970}, {"mintcream", 0xF5FFFA},
    {"mistyrose", 0xFFE4E1},   {"moccasin", 0xFFE4B5},     {"navajowhite", 0xFFDEAD}, {"navy", 0x000080},
    {"oldlace", 0xFDF5E6},     {"olive", 0x808000},        {"olivedrab", 0x6B8E23},   {"orange", 0xFFA500},
    {"orangered", 0xFF4500},   {"orchid", 0xDA70D6},       {"palegoldenrod", 0xEEE8AA}, {"palegreen", 0x98FB98},
    {"paleturquoise", 0xAFEEEE}, {"palevioletred", 0xDB7093}, {"papayawhip", 0xFFEFD5}, {"peachpuff", 0xFFDAB9},
    {"peru", 0xCD853F},        {"pink", 0xFFC0CB},         {"plum", 0xDDA0DD},        {"powderblue", 0xB0E0E6},
    {"purple", 0x800080},      {"rebeccapurple", 0x663399}, {"red", 0xFF0000},        {"rosybrown", 0xBC8F8F},
    {"royalblue", 0x4169E1},   {"saddlebrown", 0x8B4513},  {"salmon", 0xFA8072},      {"sandybrown", 0xF4A460},
    {"seagreen", 0x2E8B57},    {"seashell", 0xFFF5EE},     {"sienna", 0xA0522D},      {"silver", 0xC0C0C0},
    {"skyblue", 0x87CEEB},     {"slateblue", 0x6A5ACD},    {"slategray", 0x708090},   {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F}, {"steelblue", 0x4682B4},    {"tan", 0xD2B48C},         {"teal", 0x008080},
    {"thistle", 0xD8BFD8},     {"tomato", 0xFF6347},       {"turquoise", 0x40E0D0},   {"violet", 0xEE82EE},
    {"wheat", 0xF5DEB3},       {"white", 0xFFFFFF},        {"whitesmoke", 0xF5F5F5},  {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
};

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return std::string(s.substr(b, e - b));
}

double hueToChannel(double p, double q, double t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

// h, s, l in [0, 1].
StyleValue hslToColor(double h, double s, double l, double a) {
    h = h - std::floor(h);
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    if (s == 0.0) {
        return StyleValue::color(l, l, l, a);
    }
    const double q = l < 0.5 ? l * (1.0 + s) : l + s - l * s;
    const double p = 2.0 * l - q;
    return StyleValue::color(hueToChannel(p, q, h + 1.0 / 3.0), hueToChannel(p, q, h), hueToChannel(p, q, h - 1.0 / 3.0), a);
}

bool parseNumbers(const std::string& args, std::vector<double>& out, std::vector<bool>& percent) {
    size_t i = 0;
    while (i < args.size()) {
        while (i < args.size() && (std::isspace(static_cast<unsigned char>(args[i])) || args[i] == ',' || args[i] == '/')) {
            ++i;
        }
        if (i >= args.size()) {
            break;
        }
        char* end = nullptr;
        const double v = std::strtod(args.c_str() + i, &end);
        if (end == args.c_str() + i) {
            return false;
        }
        i = static_cast<size_t>(end - args.c_str());
        bool pct = false;
        if (i < args.size() && args[i] == '%') {
            pct = true;
            ++i;
        } else {
            // Skip units such as "deg".
            while (i < args.size() && std::isalpha(static_cast<unsigned char>(args[i]))) {
                ++i;
            }
        }
        out.push_back(v);
        percent.push_back(pct);
    }
    return true;
}

} // namespace

std::optional<StyleValue> parseCssColor(std::string_view text) {
    const std::string s = lower(trim(text));
    if (s.empty()) {
        return std::nullopt;
    }
    if (s[0] == '#') {
        const std::string hex = s.substr(1);
        if (!std::all_of(hex.begin(), hex.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) {
            return std::nullopt;
        }
        auto nib = [&](size_t i) { return std::stoi(std::string(1, hex[i]), nullptr, 16); };
        auto byte = [&](size_t i) { return std::stoi(hex.substr(i, 2), nullptr, 16); };
        if (hex.size() == 3 || hex.size() == 4) {
            return StyleValue::color(nib(0) * 17 / 255.0, nib(1) * 17 / 255.0, nib(2) * 17 / 255.0,
                                     hex.size() == 4 ? nib(3) * 17 / 255.0 : 1.0);
        }
        if (hex.size() == 6 || hex.size() == 8) {
            return StyleValue::color(byte(0) / 255.0, byte(2) / 255.0, byte(4) / 255.0, hex.size() == 8 ? byte(6) / 255.0 : 1.0);
        }
        return std::nullopt;
    }
    const size_t paren = s.find('(');
    if (paren != std::string::npos && s.back() == ')') {
        const std::string fn = trim(s.substr(0, paren));
        std::vector<double> v;
        std::vector<bool> pct;
        if (!parseNumbers(s.substr(paren + 1, s.size() - paren - 2), v, pct) || v.size() < 3 || v.size() > 4) {
            return std::nullopt;
        }
        const double a = v.size() == 4 ? (pct[3] ? v[3] / 100.0 : v[3]) : 1.0;
        if (fn == "rgb" || fn == "rgba") {
            auto ch = [&](size_t i) { return std::clamp(pct[i] ? v[i] / 100.0 : v[i] / 255.0, 0.0, 1.0); };
            return StyleValue::color(ch(0), ch(1), ch(2), std::clamp(a, 0.0, 1.0));
        }
        if (fn == "hsl" || fn == "hsla") {
            return hslToColor(v[0] / 360.0, pct[1] ? v[1] / 100.0 : v[1], pct[2] ? v[2] / 100.0 : v[2], std::clamp(a, 0.0, 1.0));
        }
        return std::nullopt;
    }
    for (const NamedColor& c : kNamedColors) {
        if (s == c.name) {
            return StyleValue::color(((c.rgb >> 16) & 0xFF) / 255.0, ((c.rgb >> 8) & 0xFF) / 255.0, (c.rgb & 0xFF) / 255.0, 1.0);
        }
    }
    if (s == "transparent") {
        return StyleValue::color(0.0, 0.0, 0.0, 0.0);
    }
    return std::nullopt;
}

// ===========================================================================
// Expression tree
// ===========================================================================

struct StyleExpressionNode {
    enum class Kind { Literal, Variable, Unary, Binary, Ternary, Call, Method, Member, Index, Array, Concat };
    using Ptr = std::shared_ptr<const StyleExpressionNode>;

    Kind kind = Kind::Literal;
    StyleValue value;   // Literal
    std::string name;   // Variable, operator, function, method, member
    std::vector<Ptr> kids;
};

struct StyleDefineTable {
    std::map<std::string, StyleExpressionNode::Ptr> defines;
};

namespace {

using Node = StyleExpressionNode;
using NodePtr = Node::Ptr;

NodePtr makeNode(Node::Kind kind, std::string name = {}, std::vector<NodePtr> kids = {}, StyleValue value = {}) {
    auto n = std::make_shared<Node>();
    n->kind = kind;
    n->name = std::move(name);
    n->kids = std::move(kids);
    n->value = std::move(value);
    return n;
}

// --- tokenizer --------------------------------------------------------------

struct Token {
    enum class Type { Number, String, Variable, Ident, Op, End } type = Type::End;
    std::string text;
    double number = 0.0;
};

// `feature['name']` and `feature["name"]` are the older spelling of `name`.
std::string normalizeVariableName(std::string name) {
    name = trim(name);
    for (const char* prefix : {"feature['", "feature[\""}) {
        const std::string p(prefix);
        if (name.rfind(p, 0) == 0 && name.size() > p.size() + 2 && name[name.size() - 1] == ']') {
            return name.substr(p.size(), name.size() - p.size() - 2);
        }
    }
    return name;
}

bool tokenize(std::string_view src, std::vector<Token>& out, std::string& error) {
    size_t i = 0;
    const size_t n = src.size();
    auto isIdentStart = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
    auto isIdent = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    while (i < n) {
        const char c = src[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
            continue;
        }
        if (c == '$' && i + 1 < n && src[i + 1] == '{') {
            const size_t end = src.find('}', i + 2);
            if (end == std::string_view::npos) {
                error = "unterminated ${";
                return false;
            }
            out.push_back({Token::Type::Variable, normalizeVariableName(std::string(src.substr(i + 2, end - i - 2))), 0.0});
            i = end + 1;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            const std::string rest(src.substr(i));
            char* end = nullptr;
            const double v = std::strtod(rest.c_str(), &end);
            const size_t len = static_cast<size_t>(end - rest.c_str());
            if (len == 0) {
                error = "bad number";
                return false;
            }
            out.push_back({Token::Type::Number, rest.substr(0, len), v});
            i += len;
            continue;
        }
        if (c == '\'' || c == '"') {
            std::string text;
            size_t j = i + 1;
            bool closed = false;
            while (j < n) {
                if (src[j] == '\\' && j + 1 < n) {
                    const char e = src[j + 1];
                    text += e == 'n' ? '\n' : e == 't' ? '\t' : e;
                    j += 2;
                    continue;
                }
                if (src[j] == c) {
                    closed = true;
                    ++j;
                    break;
                }
                text += src[j++];
            }
            if (!closed) {
                error = "unterminated string";
                return false;
            }
            out.push_back({Token::Type::String, text, 0.0});
            i = j;
            continue;
        }
        if (isIdentStart(c)) {
            size_t j = i;
            while (j < n && isIdent(src[j])) {
                ++j;
            }
            out.push_back({Token::Type::Ident, std::string(src.substr(i, j - i)), 0.0});
            i = j;
            continue;
        }
        static const char* const kOps3[] = {"===", "!=="};
        static const char* const kOps2[] = {"==", "!=", "<=", ">=", "&&", "||", "=~", "!~"};
        bool matched = false;
        for (const char* op : kOps3) {
            if (src.substr(i, 3) == op) {
                out.push_back({Token::Type::Op, op, 0.0});
                i += 3;
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }
        for (const char* op : kOps2) {
            if (src.substr(i, 2) == op) {
                out.push_back({Token::Type::Op, op, 0.0});
                i += 2;
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }
        if (std::string_view("+-*/%<>!?:()[],.").find(c) != std::string_view::npos) {
            out.push_back({Token::Type::Op, std::string(1, c), 0.0});
            ++i;
            continue;
        }
        error = std::string("unexpected character '") + c + "'";
        return false;
    }
    out.push_back({Token::Type::End, {}, 0.0});
    return true;
}

// --- parser -----------------------------------------------------------------

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : _t(std::move(tokens)) {}

    NodePtr parse(std::string& error) {
        NodePtr root = ternary();
        if (_error.empty() && peek().type != Token::Type::End) {
            fail("unexpected '" + peek().text + "'");
        }
        if (!_error.empty()) {
            error = _error;
            return nullptr;
        }
        return root;
    }

    bool usesVariables() const { return _usesVariables; }

private:
    std::vector<Token> _t;
    size_t _p = 0;
    std::string _error;
    bool _usesVariables = false;
    int _depth = 0;

    const Token& peek(size_t ahead = 0) const { return _t[std::min(_p + ahead, _t.size() - 1)]; }
    Token next() { return _t[std::min(_p++, _t.size() - 1)]; }
    bool isOp(const char* op, size_t ahead = 0) const { return peek(ahead).type == Token::Type::Op && peek(ahead).text == op; }
    bool accept(const char* op) {
        if (isOp(op)) {
            ++_p;
            return true;
        }
        return false;
    }
    void fail(const std::string& message) {
        if (_error.empty()) {
            _error = message;
        }
    }
    bool failed() const { return !_error.empty(); }

    NodePtr ternary() {
        if (++_depth > 200) {
            fail("expression too deeply nested");
            return nullptr;
        }
        NodePtr cond = binary(0);
        if (!failed() && accept("?")) {
            NodePtr a = ternary();
            if (!accept(":")) {
                fail("expected ':' in conditional");
                return nullptr;
            }
            NodePtr b = ternary();
            --_depth;
            return failed() ? nullptr : makeNode(Node::Kind::Ternary, "?:", {cond, a, b});
        }
        --_depth;
        return cond;
    }

    static int precedence(const std::string& op) {
        if (op == "||") return 1;
        if (op == "&&") return 2;
        if (op == "==" || op == "!=" || op == "===" || op == "!==" || op == "=~" || op == "!~") return 3;
        if (op == "<" || op == "<=" || op == ">" || op == ">=") return 4;
        if (op == "+" || op == "-") return 5;
        if (op == "*" || op == "/" || op == "%") return 6;
        return -1;
    }

    NodePtr binary(int minPrec) {
        NodePtr left = unary();
        while (!failed()) {
            const Token& tok = peek();
            if (tok.type != Token::Type::Op) {
                break;
            }
            const int prec = precedence(tok.text);
            if (prec < 0 || prec < minPrec || prec == 0) {
                break;
            }
            const std::string op = next().text;
            NodePtr right = binary(prec + 1);
            if (failed()) {
                return nullptr;
            }
            left = makeNode(Node::Kind::Binary, op, {left, right});
        }
        return left;
    }

    NodePtr unary() {
        if (isOp("!") || isOp("-") || isOp("+")) {
            const std::string op = next().text;
            NodePtr operand = unary();
            return failed() ? nullptr : makeNode(Node::Kind::Unary, op, {operand});
        }
        return postfix();
    }

    bool arguments(std::vector<NodePtr>& args) {
        if (!accept("(")) {
            fail("expected '('");
            return false;
        }
        if (accept(")")) {
            return true;
        }
        while (true) {
            args.push_back(ternary());
            if (failed()) {
                return false;
            }
            if (accept(")")) {
                return true;
            }
            if (!accept(",")) {
                fail("expected ',' or ')' in arguments");
                return false;
            }
        }
    }

    NodePtr postfix() {
        NodePtr node = primary();
        while (!failed() && node) {
            if (accept(".")) {
                if (peek().type != Token::Type::Ident) {
                    fail("expected a name after '.'");
                    return nullptr;
                }
                const std::string name = next().text;
                if (isOp("(")) {
                    std::vector<NodePtr> args{node};
                    if (!arguments(args)) {
                        return nullptr;
                    }
                    node = makeNode(Node::Kind::Method, name, std::move(args));
                } else {
                    node = makeNode(Node::Kind::Member, name, {node});
                }
            } else if (accept("[")) {
                NodePtr index = ternary();
                if (failed() || !accept("]")) {
                    fail("expected ']'");
                    return nullptr;
                }
                node = makeNode(Node::Kind::Index, {}, {node, index});
            } else {
                break;
            }
        }
        return node;
    }

    // A string literal that contains ${...} becomes a concatenation.
    NodePtr stringLiteral(const std::string& text) {
        if (text.find("${") == std::string::npos) {
            return makeNode(Node::Kind::Literal, {}, {}, StyleValue::string(text));
        }
        std::vector<NodePtr> parts;
        size_t i = 0;
        while (i < text.size()) {
            const size_t start = text.find("${", i);
            if (start == std::string::npos) {
                parts.push_back(makeNode(Node::Kind::Literal, {}, {}, StyleValue::string(text.substr(i))));
                break;
            }
            if (start > i) {
                parts.push_back(makeNode(Node::Kind::Literal, {}, {}, StyleValue::string(text.substr(i, start - i))));
            }
            const size_t end = text.find('}', start);
            if (end == std::string::npos) {
                fail("unterminated ${ in string");
                return nullptr;
            }
            _usesVariables = true;
            parts.push_back(makeNode(Node::Kind::Variable, normalizeVariableName(text.substr(start + 2, end - start - 2))));
            i = end + 1;
        }
        return makeNode(Node::Kind::Concat, {}, std::move(parts));
    }

    NodePtr primary() {
        const Token tok = next();
        switch (tok.type) {
            case Token::Type::Number:
                return makeNode(Node::Kind::Literal, {}, {}, StyleValue::number(tok.number));
            case Token::Type::String:
                return stringLiteral(tok.text);
            case Token::Type::Variable:
                _usesVariables = true;
                return makeNode(Node::Kind::Variable, tok.text);
            case Token::Type::Ident:
                return identifier(tok.text);
            case Token::Type::Op:
                if (tok.text == "(") {
                    NodePtr inner = ternary();
                    if (failed() || !accept(")")) {
                        fail("expected ')'");
                        return nullptr;
                    }
                    return inner;
                }
                if (tok.text == "[") {
                    std::vector<NodePtr> elements;
                    if (!accept("]")) {
                        while (true) {
                            elements.push_back(ternary());
                            if (failed()) {
                                return nullptr;
                            }
                            if (accept("]")) {
                                break;
                            }
                            if (!accept(",")) {
                                fail("expected ',' or ']' in array");
                                return nullptr;
                            }
                        }
                    }
                    if (elements.size() < 2 || elements.size() > 4) {
                        fail("an array literal has 2 to 4 numbers (a vector)");
                        return nullptr;
                    }
                    return makeNode(Node::Kind::Array, {}, std::move(elements));
                }
                fail("unexpected '" + tok.text + "'");
                return nullptr;
            case Token::Type::End:
                fail("unexpected end of expression");
                return nullptr;
        }
        return nullptr;
    }

    NodePtr identifier(const std::string& name) {
        if (name == "true" || name == "false") {
            return makeNode(Node::Kind::Literal, {}, {}, StyleValue::boolean(name == "true"));
        }
        if (name == "null") {
            return makeNode(Node::Kind::Literal, {}, {}, StyleValue::null());
        }
        if (name == "undefined") {
            return makeNode(Node::Kind::Literal);
        }
        if (name == "NaN") {
            return makeNode(Node::Kind::Literal, {}, {}, StyleValue::number(std::numeric_limits<double>::quiet_NaN()));
        }
        if (name == "Infinity") {
            return makeNode(Node::Kind::Literal, {}, {}, StyleValue::number(std::numeric_limits<double>::infinity()));
        }
        std::string fn = name;
        if (name == "Math" || (name == "Number" && isOp("."))) {
            if (!accept(".") || peek().type != Token::Type::Ident) {
                fail("expected a member after '" + name + ".'");
                return nullptr;
            }
            fn = next().text;
            if (name == "Math" && !isOp("(")) {
                static const std::unordered_map<std::string, double> kConstants = {
                    {"PI", 3.14159265358979323846}, {"E", 2.71828182845904523536}, {"LN2", 0.693147180559945309417},
                    {"LN10", 2.30258509299404568402}, {"LOG2E", 1.44269504088896340736}, {"LOG10E", 0.434294481903251827651},
                    {"SQRT2", 1.41421356237309504880}, {"SQRT1_2", 0.707106781186547524401}};
                const auto it = kConstants.find(fn);
                if (it == kConstants.end()) {
                    fail("unknown constant Math." + fn);
                    return nullptr;
                }
                return makeNode(Node::Kind::Literal, {}, {}, StyleValue::number(it->second));
            }
            if (name == "Number") {
                static const std::unordered_map<std::string, double> kNumberConstants = {
                    {"POSITIVE_INFINITY", std::numeric_limits<double>::infinity()},
                    {"NEGATIVE_INFINITY", -std::numeric_limits<double>::infinity()},
                    {"MAX_VALUE", std::numeric_limits<double>::max()},
                    {"MIN_VALUE", 5e-324},
                    {"EPSILON", std::numeric_limits<double>::epsilon()}};
                const auto it = kNumberConstants.find(fn);
                if (it != kNumberConstants.end() && !isOp("(")) {
                    return makeNode(Node::Kind::Literal, {}, {}, StyleValue::number(it->second));
                }
            }
        }
        if (!isOp("(")) {
            fail("unknown identifier '" + name + "'");
            return nullptr;
        }
        std::vector<NodePtr> args;
        if (!arguments(args)) {
            return nullptr;
        }
        return makeNode(Node::Kind::Call, fn, std::move(args));
    }
};

// --- evaluation -------------------------------------------------------------

struct EvalContext {
    const StylePropertyLookup& lookup;
    const StyleDefineTable* defines;
    int depth = 0;
};

bool truthy(const StyleValue& v) {
    switch (v.type()) {
        case StyleValue::Type::Boolean: return v.asBool();
        case StyleValue::Type::Number: return v.asNumber() != 0.0 && !std::isnan(v.asNumber());
        case StyleValue::Type::String: return !v.asString().empty();
        case StyleValue::Type::Undefined:
        case StyleValue::Type::Null: return false;
        default: return true;
    }
}

StyleValue makeVector(int n, const std::array<double, 4>& c, bool asColor = false) {
    if (asColor && n == 4) {
        return StyleValue::color(c[0], c[1], c[2], c[3]);
    }
    switch (n) {
        case 2: return StyleValue::vec2(c[0], c[1]);
        case 3: return StyleValue::vec3(c[0], c[1], c[2]);
        default: return StyleValue::vec4(c[0], c[1], c[2], c[3]);
    }
}

// a (op) b for numbers, vectors and colours.
StyleValue arithmetic(char op, const StyleValue& a, const StyleValue& b) {
    if (a.isNumber() && b.isNumber()) {
        const double x = a.asNumber();
        const double y = b.asNumber();
        switch (op) {
            case '+': return StyleValue::number(x + y);
            case '-': return StyleValue::number(x - y);
            case '*': return StyleValue::number(x * y);
            case '/': return StyleValue::number(x / y);
            case '%': return StyleValue::number(std::fmod(x, y));
            default: return {};
        }
    }
    if (op == '+' && (a.isString() || b.isString())) {
        if (a.isUndefined() || b.isUndefined()) {
            return {};
        }
        return StyleValue::string(a.toString() + b.toString());
    }
    const int na = a.componentCount();
    const int nb = b.componentCount();
    const bool asColor = a.isColor() || b.isColor();
    if (na > 0 && na == nb && op != '%') {
        std::array<double, 4> r{};
        for (size_t i = 0; i < static_cast<size_t>(na); ++i) {
            const double x = a.components()[i];
            const double y = b.components()[i];
            r[i] = op == '+' ? x + y : op == '-' ? x - y : op == '*' ? x * y : x / y;
        }
        return makeVector(na, r, asColor);
    }
    if (na > 0 && b.isNumber() && (op == '*' || op == '/')) {
        std::array<double, 4> r{};
        for (size_t i = 0; i < static_cast<size_t>(na); ++i) {
            r[i] = op == '*' ? a.components()[i] * b.asNumber() : a.components()[i] / b.asNumber();
        }
        return makeVector(na, r, a.isColor());
    }
    if (nb > 0 && a.isNumber() && op == '*') {
        std::array<double, 4> r{};
        for (size_t i = 0; i < static_cast<size_t>(nb); ++i) {
            r[i] = b.components()[i] * a.asNumber();
        }
        return makeVector(nb, r, b.isColor());
    }
    return {};
}

bool regexTest(const StyleValue& re, const std::string& text, std::smatch* match = nullptr) {
    try {
        auto flags = std::regex::ECMAScript;
        if (re.asRegExp().flags.find('i') != std::string::npos) {
            flags |= std::regex::icase;
        }
        const std::regex rx(re.asRegExp().pattern, flags);
        std::smatch local;
        return std::regex_search(text, match ? *match : local, rx);
    } catch (const std::regex_error&) {
        return false;
    }
}

StyleValue binaryOp(const std::string& op, const StyleValue& a, const StyleValue& b) {
    if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
        return arithmetic(op[0], a, b);
    }
    if (op == "==" || op == "===") {
        return StyleValue::boolean(a == b);
    }
    if (op == "!=" || op == "!==") {
        return StyleValue::boolean(a != b);
    }
    if (op == "<" || op == "<=" || op == ">" || op == ">=") {
        int cmp = 0;
        if (a.isNumber() && b.isNumber()) {
            if (std::isnan(a.asNumber()) || std::isnan(b.asNumber())) {
                return StyleValue::boolean(false);
            }
            cmp = a.asNumber() < b.asNumber() ? -1 : a.asNumber() > b.asNumber() ? 1 : 0;
        } else if (a.isString() && b.isString()) {
            cmp = a.asString().compare(b.asString());
            cmp = cmp < 0 ? -1 : cmp > 0 ? 1 : 0;
        } else {
            return StyleValue::boolean(false);
        }
        return StyleValue::boolean(op == "<" ? cmp < 0 : op == "<=" ? cmp <= 0 : op == ">" ? cmp > 0 : cmp >= 0);
    }
    if (op == "=~" || op == "!~") {
        bool hit = false;
        if (a.isRegExp() && b.isString()) {
            hit = regexTest(a, b.asString());
        } else if (b.isRegExp() && a.isString()) {
            hit = regexTest(b, a.asString());
        }
        return StyleValue::boolean(op == "=~" ? hit : !hit);
    }
    return {};
}

// Applies `fn` to a number, or to every component of a vector.
template <typename Fn>
StyleValue mapComponents(const StyleValue& v, Fn fn) {
    if (v.isNumber()) {
        return StyleValue::number(fn(v.asNumber()));
    }
    const int n = v.componentCount();
    if (n == 0) {
        return {};
    }
    std::array<double, 4> r{};
    for (size_t i = 0; i < static_cast<size_t>(n); ++i) {
        r[i] = fn(v.components()[i]);
    }
    return makeVector(n, r, v.isColor());
}

template <typename Fn>
StyleValue mapComponents2(const StyleValue& a, const StyleValue& b, Fn fn) {
    if (a.isNumber() && b.isNumber()) {
        return StyleValue::number(fn(a.asNumber(), b.asNumber()));
    }
    const int n = a.componentCount();
    if (n == 0) {
        return {};
    }
    std::array<double, 4> r{};
    for (size_t i = 0; i < static_cast<size_t>(n); ++i) {
        double y = 0.0;
        if (b.isNumber()) {
            y = b.asNumber();
        } else if (b.componentCount() == n) {
            y = b.components()[i];
        } else {
            return {};
        }
        r[i] = fn(a.components()[i], y);
    }
    return makeVector(n, r, a.isColor());
}

double dotProduct(const StyleValue& a, const StyleValue& b) {
    double s = 0.0;
    for (size_t i = 0; i < static_cast<size_t>(a.componentCount()); ++i) {
        s += a.components()[i] * b.components()[i];
    }
    return s;
}

StyleValue toVectorValue(const std::vector<StyleValue>& args, int n) {
    std::array<double, 4> c{};
    size_t filled = 0;
    for (const StyleValue& a : args) {
        if (a.isNumber()) {
            if (filled < 4) {
                c[filled++] = a.asNumber();
            }
        } else if (a.componentCount() > 0) {
            for (int i = 0; i < a.componentCount() && filled < 4; ++i) {
                c[filled++] = a.component(i);
            }
        } else {
            return {};
        }
    }
    if (filled == 0) {
        return makeVector(n, c);
    }
    if (filled == 1) { // vecN(x) splats
        c.fill(c[0]);
    } else if (filled < static_cast<size_t>(n)) {
        return {};
    }
    return makeVector(n, c);
}

StyleValue callFunction(const std::string& name, const std::vector<StyleValue>& a) {
    const size_t n = a.size();
    for (const StyleValue& v : a) {
        // `undefined` poisons a call, except for the type checks below.
        if (v.isUndefined() && name != "isNaN" && name != "isFinite" && name != "Boolean" && name != "String") {
            return {};
        }
    }
    auto num = [&](size_t i) { return a[i].asNumber(); };

    // --- colours ---
    if (name == "color") {
        if (n == 0) {
            return StyleValue::color(1, 1, 1, 1);
        }
        if (a[0].isString()) {
            auto c = parseCssColor(a[0].asString());
            if (!c) {
                return {};
            }
            if (n >= 2 && a[1].isNumber()) {
                return StyleValue::color(c->component(0), c->component(1), c->component(2), num(1));
            }
            return *c;
        }
        if ((a[0].componentCount() == 3 || a[0].componentCount() == 4) && n == 1) {
            return StyleValue::color(a[0].component(0), a[0].component(1), a[0].component(2),
                                     a[0].componentCount() == 4 ? a[0].component(3) : 1.0);
        }
        return {};
    }
    if ((name == "rgb" && n == 3) || (name == "rgba" && n == 4)) {
        for (const StyleValue& v : a) {
            if (!v.isNumber()) {
                return {};
            }
        }
        return StyleValue::color(num(0) / 255.0, num(1) / 255.0, num(2) / 255.0, n == 4 ? num(3) : 1.0);
    }
    if ((name == "hsl" && n == 3) || (name == "hsla" && n == 4)) {
        for (const StyleValue& v : a) {
            if (!v.isNumber()) {
                return {};
            }
        }
        return hslToColor(num(0), num(1), num(2), n == 4 ? num(3) : 1.0);
    }
    // --- vectors ---
    if (name == "vec2") return toVectorValue(a, 2);
    if (name == "vec3") return toVectorValue(a, 3);
    if (name == "vec4") return toVectorValue(a, 4);

    // --- conversions and checks ---
    if (name == "Boolean" && n == 1) return StyleValue::boolean(truthy(a[0]));
    if (name == "String" && n == 1) return StyleValue::string(a[0].toString());
    if (name == "Number" && n == 1) {
        if (a[0].isNumber()) return a[0];
        if (a[0].isBoolean()) return StyleValue::number(a[0].asBool() ? 1.0 : 0.0);
        if (a[0].isString()) {
            const std::string t = trim(a[0].asString());
            char* end = nullptr;
            const double v = std::strtod(t.c_str(), &end);
            return StyleValue::number(t.empty() ? 0.0 : (*end == '\0' ? v : std::numeric_limits<double>::quiet_NaN()));
        }
        return StyleValue::number(a[0].type() == StyleValue::Type::Null ? 0.0 : std::numeric_limits<double>::quiet_NaN());
    }
    if (name == "isNaN" && n == 1) {
        return StyleValue::boolean(!a[0].isNumber() || std::isnan(a[0].asNumber()));
    }
    if (name == "isFinite" && n == 1) {
        return StyleValue::boolean(a[0].isNumber() && std::isfinite(a[0].asNumber()));
    }
    if (name == "regExp" && n >= 1 && a[0].isString()) {
        return StyleValue::regExp(a[0].asString(), n >= 2 && a[1].isString() ? a[1].asString() : std::string());
    }

    // --- math ---
    if (n == 1) {
        if (name == "abs") return mapComponents(a[0], [](double x) { return std::fabs(x); });
        if (name == "sqrt") return mapComponents(a[0], [](double x) { return std::sqrt(x); });
        if (name == "cos") return mapComponents(a[0], [](double x) { return std::cos(x); });
        if (name == "sin") return mapComponents(a[0], [](double x) { return std::sin(x); });
        if (name == "tan") return mapComponents(a[0], [](double x) { return std::tan(x); });
        if (name == "acos") return mapComponents(a[0], [](double x) { return std::acos(x); });
        if (name == "asin") return mapComponents(a[0], [](double x) { return std::asin(x); });
        if (name == "atan") return mapComponents(a[0], [](double x) { return std::atan(x); });
        if (name == "radians") return mapComponents(a[0], [](double x) { return x * 3.14159265358979323846 / 180.0; });
        if (name == "degrees") return mapComponents(a[0], [](double x) { return x * 180.0 / 3.14159265358979323846; });
        if (name == "sign") return mapComponents(a[0], [](double x) { return x > 0 ? 1.0 : x < 0 ? -1.0 : 0.0; });
        if (name == "floor") return mapComponents(a[0], [](double x) { return std::floor(x); });
        if (name == "ceil") return mapComponents(a[0], [](double x) { return std::ceil(x); });
        if (name == "round") return mapComponents(a[0], [](double x) { return std::floor(x + 0.5); });
        if (name == "exp") return mapComponents(a[0], [](double x) { return std::exp(x); });
        if (name == "log") return mapComponents(a[0], [](double x) { return std::log(x); });
        if (name == "log2") return mapComponents(a[0], [](double x) { return std::log2(x); });
        if (name == "fract") return mapComponents(a[0], [](double x) { return x - std::floor(x); });
        if (name == "length" && a[0].isVector()) return StyleValue::number(std::sqrt(dotProduct(a[0], a[0])));
        if (name == "normalize" && a[0].isVector()) {
            const double len = std::sqrt(dotProduct(a[0], a[0]));
            return mapComponents(a[0], [len](double x) { return len > 0 ? x / len : 0.0; });
        }
    }
    if (n == 2) {
        if (name == "atan2" && a[0].isNumber() && a[1].isNumber()) return StyleValue::number(std::atan2(num(0), num(1)));
        if (name == "pow") return mapComponents2(a[0], a[1], [](double x, double y) { return std::pow(x, y); });
        if (name == "min") return mapComponents2(a[0], a[1], [](double x, double y) { return std::min(x, y); });
        if (name == "max") return mapComponents2(a[0], a[1], [](double x, double y) { return std::max(x, y); });
        if (name == "dot" && a[0].isVector() && a[0].componentCount() == a[1].componentCount()) {
            return StyleValue::number(dotProduct(a[0], a[1]));
        }
        if (name == "distance" && a[0].isVector() && a[0].componentCount() == a[1].componentCount()) {
            std::array<double, 4> d{};
            for (size_t i = 0; i < static_cast<size_t>(a[0].componentCount()); ++i) {
                d[i] = a[0].components()[i] - a[1].components()[i];
            }
            return StyleValue::number(std::sqrt(dotProduct(makeVector(a[0].componentCount(), d), makeVector(a[0].componentCount(), d))));
        }
        if (name == "cross" && a[0].type() == StyleValue::Type::Vec3 && a[1].type() == StyleValue::Type::Vec3) {
            return StyleValue::vec3(a[0].component(1) * a[1].component(2) - a[0].component(2) * a[1].component(1),
                                    a[0].component(2) * a[1].component(0) - a[0].component(0) * a[1].component(2),
                                    a[0].component(0) * a[1].component(1) - a[0].component(1) * a[1].component(0));
        }
    }
    if (n == 3) {
        if (name == "clamp") {
            const StyleValue lo = a[1];
            const StyleValue hi = a[2];
            if (a[0].isNumber() && lo.isNumber() && hi.isNumber()) {
                return StyleValue::number(std::clamp(num(0), std::min(num(1), num(2)), std::max(num(1), num(2))));
            }
            if (a[0].isVector()) {
                std::array<double, 4> r{};
                for (int i = 0; i < a[0].componentCount(); ++i) {
                    const double l = lo.isNumber() ? lo.asNumber() : lo.component(i);
                    const double h = hi.isNumber() ? hi.asNumber() : hi.component(i);
                    r[static_cast<size_t>(i)] = std::clamp(a[0].component(i), std::min(l, h), std::max(l, h));
                }
                return makeVector(a[0].componentCount(), r, a[0].isColor());
            }
        }
        if (name == "mix" && a[2].isNumber()) {
            const double t = a[2].asNumber();
            if (a[0].isNumber() && a[1].isNumber()) {
                return StyleValue::number(num(0) * (1.0 - t) + num(1) * t);
            }
            if (a[0].isVector() && a[0].componentCount() == a[1].componentCount()) {
                std::array<double, 4> r{};
                for (int i = 0; i < a[0].componentCount(); ++i) {
                    r[static_cast<size_t>(i)] = a[0].component(i) * (1.0 - t) + a[1].component(i) * t;
                }
                return makeVector(a[0].componentCount(), r, a[0].isColor() || a[1].isColor());
            }
        }
    }
    return {};
}

StyleValue swizzle(const StyleValue& v, const std::string& name) {
    const int n = v.componentCount();
    if (n == 0 || name.empty() || name.size() > 4) {
        return {};
    }
    std::array<double, 4> r{};
    for (size_t i = 0; i < name.size(); ++i) {
        int idx = -1;
        switch (name[i]) {
            case 'x': case 'r': idx = 0; break;
            case 'y': case 'g': idx = 1; break;
            case 'z': case 'b': idx = 2; break;
            case 'w': case 'a': idx = 3; break;
            default: return {};
        }
        if (idx >= n) {
            return {};
        }
        r[i] = v.component(idx);
    }
    if (name.size() == 1) {
        return StyleValue::number(r[0]);
    }
    return makeVector(static_cast<int>(name.size()), r);
}

StyleValue evalNode(const Node& node, EvalContext& ctx);

StyleValue evalVariable(const std::string& name, EvalContext& ctx) {
    if (ctx.defines) {
        const auto it = ctx.defines->defines.find(name);
        if (it != ctx.defines->defines.end()) {
            if (ctx.depth > 32) {
                return {}; // a define that refers to itself
            }
            ++ctx.depth;
            const StyleValue v = evalNode(*it->second, ctx);
            --ctx.depth;
            return v;
        }
    }
    return ctx.lookup ? ctx.lookup(name) : StyleValue();
}

StyleValue evalNode(const Node& node, EvalContext& ctx) {
    switch (node.kind) {
        case Node::Kind::Literal:
            return node.value;
        case Node::Kind::Variable:
            return evalVariable(node.name, ctx);
        case Node::Kind::Concat: {
            std::string out;
            for (const auto& part : node.kids) {
                const StyleValue v = evalNode(*part, ctx);
                if (v.isUndefined()) {
                    return {};
                }
                out += v.toString();
            }
            return StyleValue::string(std::move(out));
        }
        case Node::Kind::Unary: {
            const StyleValue v = evalNode(*node.kids[0], ctx);
            if (node.name == "!") {
                return v.isUndefined() ? StyleValue() : StyleValue::boolean(!truthy(v));
            }
            if (node.name == "+") {
                return v;
            }
            return mapComponents(v, [](double x) { return -x; });
        }
        case Node::Kind::Binary: {
            if (node.name == "&&" || node.name == "||") {
                const StyleValue a = evalNode(*node.kids[0], ctx);
                const bool ta = truthy(a);
                if (node.name == "&&" ? !ta : ta) {
                    return StyleValue::boolean(ta);
                }
                const StyleValue b = evalNode(*node.kids[1], ctx);
                return StyleValue::boolean(truthy(b));
            }
            const StyleValue a = evalNode(*node.kids[0], ctx);
            const StyleValue b = evalNode(*node.kids[1], ctx);
            const bool comparison = node.name == "==" || node.name == "!=" || node.name == "===" || node.name == "!==" ||
                                    node.name == "<" || node.name == "<=" || node.name == ">" || node.name == ">=" ||
                                    node.name == "=~" || node.name == "!~";
            if (!comparison && (a.isUndefined() || b.isUndefined())) {
                return {};
            }
            return binaryOp(node.name, a, b);
        }
        case Node::Kind::Ternary:
            return truthy(evalNode(*node.kids[0], ctx)) ? evalNode(*node.kids[1], ctx) : evalNode(*node.kids[2], ctx);
        case Node::Kind::Array: {
            std::vector<StyleValue> elements;
            for (const auto& k : node.kids) {
                elements.push_back(evalNode(*k, ctx));
                if (!elements.back().isNumber()) {
                    return {};
                }
            }
            return toVectorValue(elements, static_cast<int>(elements.size()));
        }
        case Node::Kind::Call: {
            std::vector<StyleValue> args;
            args.reserve(node.kids.size());
            for (const auto& k : node.kids) {
                args.push_back(evalNode(*k, ctx));
            }
            return callFunction(node.name, args);
        }
        case Node::Kind::Method: {
            const StyleValue self = evalNode(*node.kids[0], ctx);
            std::vector<StyleValue> args;
            for (size_t i = 1; i < node.kids.size(); ++i) {
                args.push_back(evalNode(*node.kids[i], ctx));
            }
            if (node.name == "toString" && args.empty()) {
                return self.isUndefined() ? StyleValue() : StyleValue::string(self.toString());
            }
            if (self.isRegExp() && args.size() == 1 && args[0].isString()) {
                if (node.name == "test") {
                    return StyleValue::boolean(regexTest(self, args[0].asString()));
                }
                if (node.name == "exec") {
                    std::smatch m;
                    if (!regexTest(self, args[0].asString(), &m)) {
                        return StyleValue::null();
                    }
                    return m.size() > 1 ? StyleValue::string(m[1].str()) : StyleValue::string(m[0].str());
                }
            }
            return {};
        }
        case Node::Kind::Member:
            return swizzle(evalNode(*node.kids[0], ctx), node.name);
        case Node::Kind::Index: {
            const StyleValue v = evalNode(*node.kids[0], ctx);
            const StyleValue i = evalNode(*node.kids[1], ctx);
            if (v.isVector() && i.isNumber() && i.asNumber() >= 0 && i.asNumber() < v.componentCount()) {
                return StyleValue::number(v.component(static_cast<int>(i.asNumber())));
            }
            return {};
        }
    }
    return {};
}

} // namespace

// ===========================================================================
// StyleExpression
// ===========================================================================

std::optional<StyleExpression> StyleExpression::parse(std::string_view text, std::string* error,
                                                      const std::map<std::string, std::string>& defines) {
    auto fail = [&](const std::string& message) -> std::optional<StyleExpression> {
        if (error) {
            *error = message + " in \"" + std::string(text) + "\"";
        }
        return std::nullopt;
    };

    std::vector<Token> tokens;
    std::string message;
    if (!tokenize(text, tokens, message)) {
        return fail(message);
    }
    Parser parser(std::move(tokens));
    NodePtr root = parser.parse(message);
    if (!root) {
        return fail(message);
    }

    StyleExpression expr;
    expr._root = root;
    expr._source = std::string(text);
    expr._constant = !parser.usesVariables();
    if (!defines.empty()) {
        auto table = std::make_shared<StyleDefineTable>();
        for (const auto& [name, source] : defines) {
            std::vector<Token> dt;
            if (!tokenize(source, dt, message)) {
                return fail("define '" + name + "': " + message);
            }
            Parser dp(std::move(dt));
            NodePtr dn = dp.parse(message);
            if (!dn) {
                return fail("define '" + name + "': " + message);
            }
            table->defines[name] = dn;
        }
        expr._defines = std::move(table);
        expr._constant = false;
    }
    return expr;
}

StyleValue StyleExpression::evaluate(const StylePropertyLookup& lookup) const {
    if (!_root) {
        return {};
    }
    EvalContext ctx{lookup, _defines.get(), 0};
    return evalNode(*_root, ctx);
}

// ===========================================================================
// Cesium3DTileStyle
// ===========================================================================

namespace {

// JSON scalar or string -> expression source text.
bool jsonToSource(const rapidjson::Value& v, std::string& out) {
    if (v.IsString()) {
        out = v.GetString();
        return true;
    }
    if (v.IsBool()) {
        out = v.GetBool() ? "true" : "false";
        return true;
    }
    if (v.IsNumber()) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.17g", v.GetDouble());
        out = buf;
        return true;
    }
    return false;
}

} // namespace

StyleValue Cesium3DTileStyle::Property::evaluate(const StylePropertyLookup& lookup) const {
    if (expression) {
        return expression->evaluate(lookup);
    }
    for (const auto& [condition, result] : conditions) {
        const StyleValue c = condition.evaluate(lookup);
        if (c.isBoolean() ? c.asBool() : truthy(c)) {
            return result.evaluate(lookup);
        }
    }
    return {};
}

std::optional<Cesium3DTileStyle> Cesium3DTileStyle::fromJson(std::string_view json, std::string* error) {
    auto fail = [&](const std::string& message) -> std::optional<Cesium3DTileStyle> {
        if (error) {
            *error = message;
        }
        return std::nullopt;
    };

    rapidjson::Document doc;
    doc.Parse(json.data(), json.size());
    if (doc.HasParseError() || !doc.IsObject()) {
        return fail("the style is not a JSON object");
    }

    Cesium3DTileStyle style;
    style._sourceKey = std::string(json);

    std::map<std::string, std::string> defines;
    if (doc.HasMember("defines")) {
        const rapidjson::Value& d = doc["defines"];
        if (!d.IsObject()) {
            return fail("\"defines\" must be an object");
        }
        for (auto it = d.MemberBegin(); it != d.MemberEnd(); ++it) {
            std::string source;
            if (!jsonToSource(it->value, source)) {
                return fail(std::string("define '") + it->name.GetString() + "' must be a string");
            }
            defines[it->name.GetString()] = source;
        }
    }

    std::string message;
    auto parseExpr = [&](const rapidjson::Value& v) -> std::optional<StyleExpression> {
        std::string source;
        if (!jsonToSource(v, source)) {
            message = "an expression must be a string, number or boolean";
            return std::nullopt;
        }
        return StyleExpression::parse(source, &message, defines);
    };

    auto parseProperty = [&](const char* key, std::optional<Property>& out) -> bool {
        if (!doc.HasMember(key)) {
            return true;
        }
        const rapidjson::Value& v = doc[key];
        Property prop;
        if (v.IsObject()) {
            if (!v.HasMember("conditions") || !v["conditions"].IsArray()) {
                message = std::string("\"") + key + "\" needs a \"conditions\" array";
                return false;
            }
            for (const rapidjson::Value& pair : v["conditions"].GetArray()) {
                if (!pair.IsArray() || pair.Size() != 2) {
                    message = std::string("each condition of \"") + key + "\" is [condition, result]";
                    return false;
                }
                auto cond = parseExpr(pair[0]);
                if (!cond) {
                    return false;
                }
                auto result = parseExpr(pair[1]);
                if (!result) {
                    return false;
                }
                prop.conditions.emplace_back(std::move(*cond), std::move(*result));
            }
        } else if (v.IsNull()) {
            return true;
        } else {
            auto e = parseExpr(v);
            if (!e) {
                return false;
            }
            prop.expression = std::move(*e);
        }
        out = std::move(prop);
        return true;
    };

    if (!parseProperty("color", style._color) || !parseProperty("show", style._show) ||
        !parseProperty("pointSize", style._pointSize)) {
        return fail(message);
    }

    if (doc.HasMember("meta") && doc["meta"].IsObject()) {
        for (auto it = doc["meta"].MemberBegin(); it != doc["meta"].MemberEnd(); ++it) {
            if (auto e = parseExpr(it->value)) {
                style._meta.emplace(it->name.GetString(), std::move(*e));
            }
        }
    }
    return style;
}

std::optional<Cesium3DTileStyle> Cesium3DTileStyle::fromExpressions(std::string_view color, std::string_view show,
                                                                   std::string_view pointSize, std::string* error) {
    Cesium3DTileStyle style;
    style._sourceKey = std::string(color) + '\n' + std::string(show) + '\n' + std::string(pointSize);
    auto set = [&](std::string_view text, std::optional<Property>& out) {
        if (text.empty()) {
            return true;
        }
        auto e = StyleExpression::parse(text, error);
        if (!e) {
            return false;
        }
        Property p;
        p.expression = std::move(*e);
        out = std::move(p);
        return true;
    };
    if (!set(color, style._color) || !set(show, style._show) || !set(pointSize, style._pointSize)) {
        return std::nullopt;
    }
    return style;
}

StyleValue Cesium3DTileStyle::meta(const std::string& name) const {
    const auto it = _meta.find(name);
    return it == _meta.end() ? StyleValue() : it->second.evaluate({});
}

StyleValue Cesium3DTileStyle::evaluateColor(const StylePropertyLookup& lookup) const {
    if (!_color) {
        return StyleValue::color(1, 1, 1, 1);
    }
    StyleValue v = _color->evaluate(lookup);
    if (v.isString()) {
        if (auto c = parseCssColor(v.asString())) {
            return *c;
        }
        return {};
    }
    if (v.type() == StyleValue::Type::Vec3) {
        return StyleValue::color(v.component(0), v.component(1), v.component(2), 1.0);
    }
    if (v.type() == StyleValue::Type::Vec4) {
        return StyleValue::color(v.component(0), v.component(1), v.component(2), v.component(3));
    }
    return v.isColor() ? v : StyleValue();
}

bool Cesium3DTileStyle::evaluateShow(const StylePropertyLookup& lookup) const {
    if (!_show) {
        return true;
    }
    const StyleValue v = _show->evaluate(lookup);
    if (v.isBoolean()) {
        return v.asBool();
    }
    if (v.isNumber()) {
        return v.asNumber() != 0.0;
    }
    return true; // undefined keeps the feature visible
}

std::optional<double> Cesium3DTileStyle::evaluatePointSize(const StylePropertyLookup& lookup) const {
    if (!_pointSize) {
        return std::nullopt;
    }
    const StyleValue v = _pointSize->evaluate(lookup);
    if (v.isNumber() && std::isfinite(v.asNumber()) && v.asNumber() > 0.0) {
        return v.asNumber();
    }
    return std::nullopt;
}

StyleResult Cesium3DTileStyle::evaluate(const StylePropertyLookup& lookup) const {
    StyleResult r;
    const StyleValue c = evaluateColor(lookup);
    if (c.isColor()) {
        for (size_t i = 0; i < 4; ++i) {
            r.color[i] = static_cast<float>(std::clamp(c.component(static_cast<int>(i)), 0.0, 1.0));
        }
    }
    r.show = evaluateShow(lookup);
    if (const auto size = evaluatePointSize(lookup)) {
        r.pointSize = static_cast<float>(*size);
    }
    return r;
}

std::vector<StyleResult> evaluateStyleForFeatures(const Cesium3DTileStyle* style, size_t featureCount,
                                                  const std::function<StylePropertyLookup(size_t feature)>& propertiesOf) {
    std::vector<StyleResult> out(featureCount + 1);
    if (!style || style->empty()) {
        return out;
    }
    const StylePropertyLookup none = [](std::string_view) { return StyleValue(); };
    out[0] = style->evaluate(none);
    for (size_t i = 0; i < featureCount; ++i) {
        out[i + 1] = style->evaluate(propertiesOf ? propertiesOf(i) : none);
    }
    return out;
}

std::vector<float> packStyleLookup(const std::vector<StyleResult>& cells, StyleColorBlendMode mode, float blendAmount,
                                   uint32_t* outRows) {
    const uint32_t rows = std::max(1u, StyleLookupLayout::rowsFor(cells.size()));
    if (outRows) {
        *outRows = rows;
    }
    std::vector<float> data(static_cast<size_t>(StyleLookupLayout::kWidth) * rows * 4, 0.0f);
    for (size_t i = 0; i < cells.size(); ++i) {
        const StyleResult& c = cells[i];
        const size_t row = i / StyleLookupLayout::kFeaturesPerRow;
        const size_t col = (i % StyleLookupLayout::kFeaturesPerRow) * 2;
        float* texel = &data[(row * StyleLookupLayout::kWidth + col) * 4];
        texel[0] = c.color[0];
        texel[1] = c.color[1];
        texel[2] = c.color[2];
        texel[3] = c.show ? c.color[3] : 0.0f;
        texel[4] = c.pointSize;
        texel[5] = static_cast<float>(mode);
        texel[6] = blendAmount;
        texel[7] = 1.0f;
    }
    return data;
}

} // namespace cesium_bgfx
