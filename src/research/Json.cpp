#include <research/Json.h>
#include <cstdlib>
namespace nanshe::research {
const JsonValue* JsonValue::get(const std::string& key) const noexcept {
    if (type != Type::Object) return nullptr;
    for (const auto& m : members) if (m.first == key) return &m.second;
    return nullptr;
}
const std::string* JsonValue::str(const std::string& key) const noexcept {
    const JsonValue* v = get(key);
    return v && v->type == Type::String ? &v->text : nullptr;
}
namespace {
struct Parser {
    const std::string& s;
    std::size_t i = 0, nodes = 0;
    JsonLimits lim;
    std::string err;
    bool fail(const char* m) { if (err.empty()) err = std::string(m) + " at byte " + std::to_string(i); return false; }
    void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }
    static void put_utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o.push_back(static_cast<char>(cp));
        else if (cp < 0x800) { o.push_back(static_cast<char>(0xC0 | (cp >> 6))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) { o.push_back(static_cast<char>(0xE0 | (cp >> 12))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
        else { o.push_back(static_cast<char>(0xF0 | (cp >> 18))); o.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    }
    bool hex4(unsigned& v) {
        if (s.size() - i < 4) return fail("short \\u escape");
        v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }
    bool string(std::string& o) {
        if (i >= s.size() || s[i] != '"') return fail("expected string");
        ++i;
        for (;;) {
            if (i >= s.size()) return fail("unterminated string");
            if (o.size() > lim.max_string) return fail("string too long");
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == '"') { ++i; return true; }
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                // validate UTF-8 sequence
                std::size_t n = c < 0x80 ? 1 : (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
                if (n == 0 || s.size() - i < n) return fail("invalid UTF-8");
                if (n > 1) {
                    const unsigned char d = static_cast<unsigned char>(s[i + 1]);
                    if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return fail("invalid UTF-8");
                    for (std::size_t k = 1; k < n; ++k) if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return fail("invalid UTF-8");
                }
                o.append(s, i, n); i += n; continue;
            }
            ++i;
            if (i >= s.size()) return fail("bad escape");
            const char e = s[i++];
            switch (e) {
            case '"': o.push_back('"'); break; case '\\': o.push_back('\\'); break; case '/': o.push_back('/'); break;
            case 'b': o.push_back('\b'); break; case 'f': o.push_back('\f'); break; case 'n': o.push_back('\n'); break;
            case 'r': o.push_back('\r'); break; case 't': o.push_back('\t'); break;
            case 'u': {
                unsigned cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (s.size() - i < 6 || s[i] != '\\' || s[i + 1] != 'u') return fail("unpaired surrogate");
                    i += 2;
                    unsigned lo = 0;
                    if (!hex4(lo)) return false;
                    if (lo < 0xDC00 || lo > 0xDFFF) return fail("unpaired surrogate");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) return fail("unpaired surrogate");
                if (cp == 0) return fail("NUL escape");
                put_utf8(o, cp);
                break;
            }
            default: return fail("bad escape");
            }
        }
    }
    bool number(JsonValue& v) {
        const std::size_t start = i;
        if (s[i] == '-') ++i;
        if (i >= s.size()) return fail("bad number");
        if (s[i] == '0') ++i;
        else if (s[i] >= '1' && s[i] <= '9') while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        else return fail("bad number");
        if (i < s.size() && s[i] == '.') { ++i; if (i >= s.size() || s[i] < '0' || s[i] > '9') return fail("bad number"); while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i; }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            ++i; if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            if (i >= s.size() || s[i] < '0' || s[i] > '9') return fail("bad number");
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
        }
        if (i - start > 64) return fail("number too long");
        v.type = JsonValue::Type::Number;
        v.text = s.substr(start, i - start);
        v.number = std::strtod(v.text.c_str(), nullptr);
        return true;
    }
    bool value(JsonValue& v, std::size_t depth) {
        if (depth > lim.max_depth) return fail("nesting too deep");
        if (++nodes > lim.max_nodes) return fail("too many values");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        const char c = s[i];
        if (c == '{') {
            v.type = JsonValue::Type::Object; ++i; ws();
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!string(key)) return false;
                for (const auto& m : v.members) if (m.first == key) return fail("duplicate object key");
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                ++i;
                JsonValue child;
                if (!value(child, depth + 1)) return false;
                v.members.emplace_back(std::move(key), std::move(child));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == '}') { ++i; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            v.type = JsonValue::Type::Array; ++i; ws();
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            for (;;) {
                JsonValue child;
                if (!value(child, depth + 1)) return false;
                v.items.push_back(std::move(child));
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == ']') { ++i; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { v.type = JsonValue::Type::String; return string(v.text); }
        if (s.compare(i, 4, "true") == 0) { v.type = JsonValue::Type::Bool; v.boolean = true; i += 4; return true; }
        if (s.compare(i, 5, "false") == 0) { v.type = JsonValue::Type::Bool; i += 5; return true; }
        if (s.compare(i, 4, "null") == 0) { v.type = JsonValue::Type::Null; i += 4; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) return number(v);
        return fail("unexpected character");
    }
};
} // namespace
bool parse_json(const std::string& input, JsonValue& out, std::string& error, JsonLimits limits) {
    out = JsonValue{};
    if (input.size() > limits.max_bytes) { error = "document too large"; return false; }
    Parser p{input, 0, 0, limits, {}};
    JsonValue v;
    if (!p.value(v, 0)) { error = p.err; return false; }
    p.ws();
    if (p.i != input.size()) { error = "trailing data at byte " + std::to_string(p.i); return false; }
    out = std::move(v);
    error.clear();
    return true;
}
} // namespace nanshe::research
