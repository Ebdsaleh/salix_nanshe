#include <datapacket/RedirectPolicy.h>
#include <datapacket/NetworkPolicy.h>
#include <vector>
namespace salix::datapacket {
namespace {
char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
bool ieq(const std::string& s, std::size_t at, const char* lit) noexcept {
    for (std::size_t i = 0; lit[i]; ++i)
        if (at + i >= s.size() || lower(s[at + i]) != lit[i]) return false;
    return true;
}
int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
bool unreserved(unsigned v) noexcept {
    return (v >= 'A' && v <= 'Z') || (v >= 'a' && v <= 'z') || (v >= '0' && v <= '9') ||
           v == '-' || v == '.' || v == '_' || v == '~';
}
// Percent-normalise one component; false on malformed or control escapes.
bool normalise_escapes(const std::string& in, std::string& out) noexcept {
    static const char* up = "0123456789ABCDEF";
    out.clear();
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '%') { out.push_back(in[i]); continue; }
        if (i + 2 >= in.size()) return false;
        const int h = hex_value(in[i + 1]), l = hex_value(in[i + 2]);
        if (h < 0 || l < 0) return false;
        const unsigned v = static_cast<unsigned>(h * 16 + l);
        if (v < 0x20 || v == 0x7f) return false;
        if (unreserved(v)) out.push_back(static_cast<char>(v));
        else { out.push_back('%'); out.push_back(up[h]); out.push_back(up[l]); }
        i += 2;
    }
    return true;
}
// RFC 3986 5.2.4 over an absolute path that starts with '/'.
std::string remove_dot_segments(const std::string& path) {
    std::vector<std::string> out;
    bool directory = false;
    std::size_t i = 1;
    for (;;) {
        const auto slash = path.find('/', i);
        const std::string seg = path.substr(i, slash == std::string::npos ? std::string::npos : slash - i);
        if (seg == "..") { if (!out.empty()) out.pop_back(); directory = true; }
        else if (seg == ".") directory = true;
        else { out.push_back(seg); directory = false; }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    std::string res;
    for (const auto& s : out) { res.push_back('/'); res += s; }
    if (directory) res.push_back('/');
    if (res.empty()) res = "/";
    return res;
}
} // namespace

bool is_redirect_status(std::uint16_t s) noexcept {
    return s == 301 || s == 302 || s == 303 || s == 307 || s == 308;
}

bool canonicalise_https_url(const std::string& raw, std::string& canonical) noexcept {
    canonical.clear();
    if (raw.size() < 12 || raw.size() > MaxLocationBytes || !ieq(raw, 0, "https://")) return false;
    const auto end = raw.find_first_of("/?", 8);
    const auto limit = end == std::string::npos ? raw.size() : end;
    std::string host = raw.substr(8, limit - 8);
    for (auto& c : host) c = lower(c);
    const std::string tail = raw.substr(limit);
    const auto q = tail.find('?');
    std::string path = tail.substr(0, q), query = q == std::string::npos ? "" : tail.substr(q);
    try {
        std::string p, qq;
        if (!normalise_escapes(path, p) || !normalise_escapes(query, qq)) return false;
        if (p.empty()) p = "/";
        std::string out = "https://" + host + remove_dot_segments(p) + qq;
        std::string h;
        if (out.size() > MaxLocationBytes || !parse_https_url(out, h) || h != host) return false;
        canonical = std::move(out);
        return true;
    } catch (...) { return false; }
}

LocationVerdict resolve_redirect_target(const std::string& base, const std::string& location,
                                        std::string& next) noexcept {
    next.clear();
    if (location.empty()) return LocationVerdict::Empty;
    if (location.size() > MaxLocationBytes) return LocationVerdict::TooLong;
    for (unsigned char c : location)
        if (c <= 0x20 || c >= 0x7f || c == '\\') return LocationVerdict::BadCharacters;
    if (location[0] == '/') {
        if (location.size() > 1 && location[1] == '/') return LocationVerdict::Unsupported;
        std::string host;
        if (!parse_https_url(base, host)) return LocationVerdict::Malformed;
        return canonicalise_https_url("https://" + host + location, next)
                   ? LocationVerdict::Ok : LocationVerdict::Malformed;
    }
    const auto colon = location.find(':');
    const auto slash = location.find_first_of("/?");
    if (colon == std::string::npos || (slash != std::string::npos && slash < colon))
        return LocationVerdict::Unsupported;      // document-relative, query-only, "//" handled above
    if (location.compare(colon, 3, "://") != 0) return LocationVerdict::SchemeNotHttps;
    if (colon == 5 && ieq(location, 0, "https")) {
        return canonicalise_https_url(location, next) ? LocationVerdict::Ok
                                                      : LocationVerdict::Malformed;
    }
    if (colon == 4 && ieq(location, 0, "http")) return LocationVerdict::Downgrade;
    return LocationVerdict::SchemeNotHttps;
}
} // namespace salix::datapacket
