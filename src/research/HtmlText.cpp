#include <research/HtmlText.h>
#include <algorithm>
#include <cstring>
#include <string_view>
namespace nanshe::research {
namespace {
std::string lower_ascii(std::string_view s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return r;
}
void put_utf8(std::string& o, unsigned cp) {
    if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) cp = 0xFFFD;
    if (cp < 0x80) o.push_back(static_cast<char>(cp));
    else if (cp < 0x800) { o.push_back(static_cast<char>(0xC0 | (cp >> 6))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { o.push_back(static_cast<char>(0xE0 | (cp >> 12))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else { o.push_back(static_cast<char>(0xF0 | (cp >> 18))); o.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
}
struct Entity { const char* name; unsigned cp; };
constexpr Entity Entities[] = {
    {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}, {"nbsp", ' '},
    {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
    {"ldquo", 0x201C}, {"rdquo", 0x201D}, {"copy", 0xA9}, {"reg", 0xAE}, {"trade", 0x2122},
    {"deg", 0xB0}, {"middot", 0xB7}, {"times", 0xD7}, {"laquo", 0xAB}, {"raquo", 0xBB},
    {"bull", 0x2022}, {"euro", 0x20AC}, {"pound", 0xA3}, {"eacute", 0xE9}, {"shy", 0}, {"zwj", 0}, {"zwnj", 0},
};
// Decodes one character reference at s[i] == '&'; returns bytes consumed (0 if not one).
std::size_t entity(std::string_view s, std::size_t i, std::string& out) {
    const std::size_t semi = s.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 12) return 0;
    const std::string_view body = s.substr(i + 1, semi - i - 1);
    if (body.empty()) return 0;
    if (body.front() == '#') {
        unsigned cp = 0;
        const bool hex = body.size() > 1 && (body[1] == 'x' || body[1] == 'X');
        const std::string_view digits = body.substr(hex ? 2 : 1);
        if (digits.empty() || digits.size() > 7) return 0;
        for (const char c : digits) {
            unsigned d;
            if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
            else if (hex && c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a' + 10);
            else if (hex && c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A' + 10);
            else return 0;
            cp = cp * (hex ? 16u : 10u) + d;
        }
        if (cp < 0x20 && cp != '\t' && cp != '\n') cp = ' ';
        put_utf8(out, cp);
        return semi - i + 1;
    }
    for (const auto& e : Entities) {
        if (body == e.name) { if (e.cp) put_utf8(out, e.cp); return semi - i + 1; }
    }
    return 0;
}
bool skip_element(const std::string& tag) {
    static const char* const skipped[] = {"script", "style", "noscript", "template", "svg", "iframe", "object",
                                          "embed", "canvas", "nav", "footer", "form", "select", "button", "head", "math"};
    for (const char* t : skipped) if (tag == t) return true;
    return false;
}
bool block_element(const std::string& tag) {
    static const char* const blocks[] = {"p", "div", "br", "li", "ul", "ol", "h1", "h2", "h3", "h4", "h5", "h6", "tr", "td", "th",
                                         "table", "section", "article", "header", "main", "aside", "blockquote", "pre", "hr",
                                         "dd", "dt", "dl", "figure", "figcaption", "caption", "summary", "details", "address"};
    for (const char* t : blocks) if (tag == t) return true;
    return false;
}
// Appends decoded text with whitespace collapsing; inserts at most one blank line.
struct Sink {
    std::string out;
    std::size_t cap;
    bool truncated = false;
    bool space = false, newline = true;
    void text(std::string_view s) {
        for (std::size_t i = 0; i < s.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') { if (!newline) space = true; continue; }
            if (c < 0x20 || c == 0x7f) continue;
            if (space) { push(" "); space = false; }
            std::size_t n = 1;
            if (c >= 0xC2 && c <= 0xDF) n = 2; else if (c >= 0xE0 && c <= 0xEF) n = 3; else if (c >= 0xF0 && c <= 0xF4) n = 4;
            else if (c >= 0x80) { push("\xEF\xBF\xBD"); continue; }          // stray continuation byte
            if (i + n > s.size()) { push("\xEF\xBF\xBD"); break; }
            push(s.substr(i, n)); i += n - 1;
        }
    }
    void push(std::string_view s) {
        if (truncated) return;
        if (out.size() + s.size() > cap) { truncated = true; return; }
        out.append(s.data(), s.size());
        newline = false;
    }
    void block() {
        space = false;
        if (newline || out.empty()) return;
        if (out.size() + 1 > cap) { truncated = true; return; }
        out.push_back('\n');
        newline = true;
    }
};
} // namespace

std::string utf8_prefix(const std::string& s, std::size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    std::size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return s.substr(0, n);
}

ExtractedText html_to_text(const std::string& html, std::size_t max_bytes) {
    ExtractedText result;
    Sink sink{std::string(), max_bytes};
    std::string title;
    const std::string_view s(html);
    std::size_t i = 0;
    std::string skipping;      // element whose content is dropped
    int skip_depth = 0;
    bool in_title = false;
    std::string pending;       // text run awaiting entity decoding
    auto flush = [&]() {
        if (pending.empty()) return;
        std::string decoded;
        for (std::size_t k = 0; k < pending.size();) {
            if (pending[k] == '&') { const std::size_t n = entity(pending, k, decoded); if (n) { k += n; continue; } }
            decoded.push_back(pending[k++]);
        }
        if (in_title) { if (title.size() < 400) title += decoded; }
        else if (skipping.empty()) sink.text(decoded);
        pending.clear();
    };
    while (i < s.size() && !sink.truncated) {
        const char c = s[i];
        if (c != '<') { if (skipping.empty() || in_title) pending.push_back(c); ++i; continue; }
        // comment / doctype / CDATA / processing instruction
        if (s.compare(i, 4, "<!--") == 0) { flush(); const auto e = s.find("-->", i + 4); i = e == std::string_view::npos ? s.size() : e + 3; continue; }
        if (s.compare(i, 9, "<![CDATA[") == 0) { flush(); const auto e = s.find("]]>", i + 9); i = e == std::string_view::npos ? s.size() : e + 3; continue; }
        if (i + 1 < s.size() && (s[i + 1] == '!' || s[i + 1] == '?')) { flush(); const auto e = s.find('>', i + 1); i = e == std::string_view::npos ? s.size() : e + 1; continue; }
        // tag name
        std::size_t j = i + 1;
        const bool closing = j < s.size() && s[j] == '/';
        if (closing) ++j;
        std::size_t k = j;
        while (k < s.size() && ((s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z') || (s[k] >= '0' && s[k] <= '9'))) ++k;
        if (k == j) { if (skipping.empty() || in_title) pending.push_back('<'); ++i; continue; }   // a literal '<'
        const std::string tag = lower_ascii(s.substr(j, k - j));
        // end of tag, honouring quoted attribute values
        char quote = 0; std::size_t e = k;
        for (; e < s.size(); ++e) {
            if (quote) { if (s[e] == quote) quote = 0; continue; }
            if (s[e] == '"' || s[e] == '\'') quote = s[e];
            else if (s[e] == '>') break;
        }
        const bool self_closing = e > 0 && e < s.size() && s[e - 1] == '/';
        i = e == s.size() ? s.size() : e + 1;
        flush();
        if (tag == "title" && skip_depth <= 1) {
            if (!closing && !self_closing) in_title = true; else in_title = false;
            continue;
        }
        if (!skipping.empty()) {
            if (tag == skipping) {
                if (closing) { if (--skip_depth == 0) skipping.clear(); }
                else if (!self_closing) ++skip_depth;
            }
            // raw-text elements: jump straight to the matching close tag
            if (!skipping.empty() && (skipping == "script" || skipping == "style")) {
                const std::string close = "</" + skipping;
                std::size_t at = i;
                for (;;) {
                    const std::size_t f = lower_ascii(s.substr(at, std::min<std::size_t>(s.size() - at, 1u << 20))).find(close);
                    if (f == std::string::npos) { i = s.size(); break; }
                    at += f;
                    const auto gt = s.find('>', at);
                    i = gt == std::string_view::npos ? s.size() : gt + 1;
                    skipping.clear(); skip_depth = 0;
                    break;
                }
            }
            continue;
        }
        if (!closing && !self_closing && skip_element(tag)) {
            skipping = tag; skip_depth = 1;
            if (tag == "script" || tag == "style") {
                const std::string close = "</" + tag;
                const std::size_t f = lower_ascii(s.substr(i, std::min<std::size_t>(s.size() - i, 1u << 20))).find(close);
                if (f == std::string::npos) { i = s.size(); }
                else { const auto gt = s.find('>', i + f); i = gt == std::string_view::npos ? s.size() : gt + 1; }
                skipping.clear(); skip_depth = 0;
            }
            continue;
        }
        if (block_element(tag)) sink.block();
        else if (tag == "img" || tag == "input" || tag == "meta" || tag == "link") continue;
        else sink.space = sink.space || !sink.newline;   // inline boundary acts as whitespace
    }
    flush();
    result.truncated = sink.truncated;
    while (!sink.out.empty() && (sink.out.back() == '\n' || sink.out.back() == ' ')) sink.out.pop_back();
    result.text = std::move(sink.out);
    Sink t{std::string(), 200};
    t.text(title);
    result.title = std::move(t.out);
    return result;
}

ExtractedText plain_to_text(const std::string& text, std::size_t max_bytes) {
    ExtractedText r;
    Sink sink{std::string(), max_bytes};
    std::size_t start = 0;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == '\n') {
            sink.text(std::string_view(text).substr(start, i - start));
            sink.block();
            start = i + 1;
            if (sink.truncated) break;
        }
    }
    r.truncated = sink.truncated;
    while (!sink.out.empty() && (sink.out.back() == '\n' || sink.out.back() == ' ')) sink.out.pop_back();
    r.text = std::move(sink.out);
    return r;
}
} // namespace nanshe::research
