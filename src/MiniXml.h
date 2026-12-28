#pragma once

// A small non-validating XML reader: elements, attributes, text, CDATA,
// comments and the standard entities. Enough for KML; no DTDs or namespaces
// (prefixes are dropped from names).

#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cesium_bgfx::detail {

struct XmlNode {
    std::string name;
    std::map<std::string, std::string> attributes;
    std::string text; // concatenated character data directly inside this element
    std::vector<std::unique_ptr<XmlNode>> children;

    const XmlNode* child(std::string_view childName) const {
        for (const auto& c : children) {
            if (c->name == childName) {
                return c.get();
            }
        }
        return nullptr;
    }
    std::string childText(std::string_view childName) const {
        const XmlNode* c = child(childName);
        return c ? c->text : std::string();
    }
    std::string attribute(const std::string& key) const {
        const auto it = attributes.find(key);
        return it == attributes.end() ? std::string() : it->second;
    }
};

class XmlParser {
public:
    // Returns the root element, or null with `error` set.
    static std::unique_ptr<XmlNode> parse(std::string_view xml, std::string& error) {
        XmlParser p(xml);
        auto root = p.parseDocument();
        if (!root) {
            error = p._error.empty() ? "XML: no root element" : p._error;
        }
        return root;
    }

private:
    explicit XmlParser(std::string_view s) : _s(s) {}

    std::string_view _s;
    size_t _i = 0;
    std::string _error;

    bool atEnd() const { return _i >= _s.size(); }
    bool startsWith(std::string_view t) const { return _s.substr(_i, t.size()) == t; }
    void skipWs() {
        while (!atEnd() && (_s[_i] == ' ' || _s[_i] == '\t' || _s[_i] == '\r' || _s[_i] == '\n')) {
            ++_i;
        }
    }
    bool skipPast(std::string_view marker) {
        const size_t p = _s.find(marker, _i);
        if (p == std::string_view::npos) {
            _i = _s.size();
            return false;
        }
        _i = p + marker.size();
        return true;
    }
    static std::string localName(std::string name) {
        const size_t colon = name.rfind(':');
        return colon == std::string::npos ? name : name.substr(colon + 1);
    }
    static std::string decode(std::string_view in) {
        std::string out;
        for (size_t i = 0; i < in.size(); ++i) {
            if (in[i] != '&') {
                out += in[i];
                continue;
            }
            const size_t semi = in.find(';', i);
            if (semi == std::string_view::npos || semi - i > 10) {
                out += in[i];
                continue;
            }
            const std::string_view ent = in.substr(i + 1, semi - i - 1);
            if (ent == "amp") {
                out += '&';
            } else if (ent == "lt") {
                out += '<';
            } else if (ent == "gt") {
                out += '>';
            } else if (ent == "quot") {
                out += '"';
            } else if (ent == "apos") {
                out += '\'';
            } else if (!ent.empty() && ent[0] == '#') {
                const unsigned long cp = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X')
                                             ? std::strtoul(std::string(ent.substr(2)).c_str(), nullptr, 16)
                                             : std::strtoul(std::string(ent.substr(1)).c_str(), nullptr, 10);
                if (cp < 0x80) {
                    out += static_cast<char>(cp);
                } else if (cp < 0x800) {
                    out += static_cast<char>(0xC0 | (cp >> 6));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                } else if (cp < 0x10000) {
                    out += static_cast<char>(0xE0 | (cp >> 12));
                    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                } else {
                    out += static_cast<char>(0xF0 | (cp >> 18));
                    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (cp & 0x3F));
                }
            } else {
                out += in.substr(i, semi - i + 1);
            }
            i = semi;
        }
        return out;
    }

    std::unique_ptr<XmlNode> parseDocument() {
        while (!atEnd()) {
            skipWs();
            if (startsWith("<?")) {
                skipPast("?>");
            } else if (startsWith("<!--")) {
                skipPast("-->");
            } else if (startsWith("<!")) {
                skipPast(">");
            } else if (startsWith("<")) {
                return parseElement();
            } else {
                ++_i;
            }
        }
        return nullptr;
    }

    std::unique_ptr<XmlNode> parseElement() {
        ++_i; // '<'
        auto node        = std::make_unique<XmlNode>();
        const size_t beg = _i;
        while (!atEnd() && !std::isspace(static_cast<unsigned char>(_s[_i])) && _s[_i] != '>' && _s[_i] != '/') {
            ++_i;
        }
        node->name = localName(std::string(_s.substr(beg, _i - beg)));
        // Attributes.
        while (!atEnd()) {
            skipWs();
            if (atEnd()) {
                break;
            }
            if (_s[_i] == '/') {
                skipPast(">");
                return node; // self-closing
            }
            if (_s[_i] == '>') {
                ++_i;
                break;
            }
            const size_t nb = _i;
            while (!atEnd() && _s[_i] != '=' && _s[_i] != '>' && !std::isspace(static_cast<unsigned char>(_s[_i]))) {
                ++_i;
            }
            const std::string key = localName(std::string(_s.substr(nb, _i - nb)));
            skipWs();
            if (!atEnd() && _s[_i] == '=') {
                ++_i;
                skipWs();
                if (!atEnd() && (_s[_i] == '"' || _s[_i] == '\'')) {
                    const char quote = _s[_i++];
                    const size_t vb  = _i;
                    while (!atEnd() && _s[_i] != quote) {
                        ++_i;
                    }
                    node->attributes[key] = decode(_s.substr(vb, _i - vb));
                    ++_i;
                }
            }
        }
        // Content.
        while (!atEnd()) {
            if (startsWith("</")) {
                skipPast(">");
                return node;
            }
            if (startsWith("<!--")) {
                skipPast("-->");
            } else if (startsWith("<![CDATA[")) {
                const size_t b = _i + 9;
                const size_t e = _s.find("]]>", b);
                const size_t stop = e == std::string_view::npos ? _s.size() : e;
                node->text += std::string(_s.substr(b, stop - b));
                _i = e == std::string_view::npos ? _s.size() : e + 3;
            } else if (startsWith("<?")) {
                skipPast("?>");
            } else if (_s[_i] == '<') {
                node->children.push_back(parseElement());
            } else {
                const size_t b = _i;
                while (!atEnd() && _s[_i] != '<') {
                    ++_i;
                }
                node->text += decode(_s.substr(b, _i - b));
            }
        }
        _error = "XML: unexpected end of document inside <" + node->name + ">";
        return node;
    }
};

} // namespace cesium_bgfx::detail
