// BICP ingress, deterministic segmentation and lexical survey (no model, no I/O).
#include <bicp/Bicp.h>
#include <bicp/CxxLex.h>
#include <datapacket/Sha256.h>
#include <engine/llama/Granite33TextChat.h>
#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <tuple>

namespace nanshe::bicp {

const char* error_name(Error e) noexcept {
    switch (e) {
    case Error::None: return "none";
    case Error::UnsupportedModality: return "unsupported-modality";
    case Error::InputLimit: return "input-limit";
    case Error::InvalidEncoding: return "invalid-encoding";
    case Error::UnsafeText: return "unsafe-text";
    case Error::Unavailable: return "unavailable";
    case Error::PermissionDenied: return "permission-denied";
    case Error::StaleSnapshot: return "stale-snapshot";
    case Error::NoEvidence: return "no-evidence";
    case Error::Budget: return "budget";
    case Error::Deadline: return "deadline";
    case Error::Cancelled: return "cancelled";
    case Error::MemoryPressure: return "memory-pressure";
    case Error::Corrupt: return "corrupt";
    case Error::Mismatch: return "mismatch";
    case Error::Invariant: return "invariant";
    }
    return "unknown";
}
const char* modality_name(Modality m) noexcept {
    switch (m) {
    case Modality::PlainText: return "text";
    case Modality::Markdown: return "markdown";
    case Modality::CxxText: return "cxx";
    case Modality::PassiveResearchText: return "research";
    }
    return "unknown";
}
const char* phase_name(Phase p) noexcept {
    switch (p) {
    case Phase::Survey: return "survey";
    case Phase::Observe: return "observe";
    case Phase::Recheck: return "recheck";
    case Phase::Synthesize: return "synthesize";
    }
    return "unknown";
}
const char* scope_name(Scope s) noexcept {
    switch (s) {
    case Scope::Covered: return "covered";
    case Scope::Qualified: return "qualified";
    case Scope::Incomplete: return "incomplete";
    case Scope::NotAttempted: return "not-attempted";
    }
    return "unknown";
}
const char* knowledge_name(Knowledge k) noexcept {
    switch (k) {
    case Knowledge::LiteralQuote: return "quote";
    case Knowledge::Observation: return "observation";
    case Knowledge::Interpretation: return "interpretation";
    case Knowledge::Conflict: return "conflict";
    case Knowledge::Unknown: return "unknown";
    }
    return "unknown";
}

Digest sha256(std::string_view bytes) noexcept {
    return salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
}
std::string hex(const Digest& d, std::size_t chars) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (const auto b : d) { out.push_back(digits[b >> 4]); out.push_back(digits[b & 15]); }
    return out.substr(0, std::min(chars, out.size()));
}

std::uint32_t SourceSnapshot::line_count() const noexcept {
    return static_cast<std::uint32_t>(line_starts.size());
}
std::uint32_t SourceSnapshot::line_of(std::uint64_t offset) const noexcept {
    if (line_starts.empty()) return 0;
    const auto it = std::upper_bound(line_starts.begin(), line_starts.end(), offset);
    return static_cast<std::uint32_t>(it - line_starts.begin());
}
std::uint64_t SourceSnapshot::line_begin(std::uint32_t line) const noexcept {
    if (line == 0 || line > line_starts.size()) return bytes.size();
    return line_starts[line - 1];
}
std::uint64_t SourceSnapshot::line_end(std::uint32_t line) const noexcept {
    if (line == 0 || line >= line_starts.size()) return bytes.size();
    return line_starts[line];
}

namespace {
bool utf8_boundary(std::string_view s, std::uint64_t at) noexcept {
    if (at >= s.size()) return at == s.size();
    return (static_cast<unsigned char>(s[static_cast<std::size_t>(at)]) & 0xC0u) != 0x80u;
}
bool binary_signature(std::string_view b) noexcept {
    static const std::string_view sigs[] = {
        std::string_view("\x7f" "ELF", 4), std::string_view("MZ", 2), std::string_view("%PDF", 4),
        std::string_view("PK\x03\x04", 4), std::string_view("\x89PNG", 4), std::string_view("GIF8", 4),
        std::string_view("\xff\xd8\xff", 3), std::string_view("\x1f\x8b", 2), std::string_view("7z\xbc\xaf", 4),
        std::string_view("Rar!", 4), std::string_view("\xd0\xcf\x11\xe0", 4), std::string_view("RIFF", 4),
        std::string_view("BZh", 3), std::string_view("\xfd" "7zXZ", 5), std::string_view("OggS", 4),
        std::string_view("GGUF", 4)};
    for (const auto& s : sigs) if (b.size() >= s.size() && b.compare(0, s.size(), s) == 0) return true;
    return false;
}
} // namespace

SourceSet::SourceSet(IngressLimits limits) : limits_(limits) {}

Error SourceSet::admit(Modality modality, std::string_view label, std::string_view origin,
                       std::string bytes, SourceId* id) {
    if (sources_.size() >= limits_.max_sources) return Error::InputLimit;
    if (bytes.empty() || bytes.size() > limits_.per_source_bytes ||
        total_ + bytes.size() > limits_.total_bytes) return Error::InputLimit;
    if (binary_signature(bytes)) return Error::UnsupportedModality;
    for (const char ch : bytes) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v') return Error::InvalidEncoding;
    }
    if (!core::valid_utf8(bytes)) return Error::InvalidEncoding;
    // Source text later becomes literal stage data: refuse model control-token text outright.
    if (!engine::llama::chat::safe_literal_text(bytes)) return Error::UnsafeText;
    auto s = std::make_shared<SourceSnapshot>();
    s->id = static_cast<SourceId>(sources_.size() + 1);
    s->modality = modality;
    s->label = sanitize_label(label);
    s->origin = std::string(origin.substr(0, 512));
    s->bytes = std::move(bytes);
    s->digest = sha256(s->bytes);
    s->line_starts.push_back(0);
    for (std::size_t i = 0; i + 1 < s->bytes.size(); ++i)
        if (s->bytes[i] == '\n') s->line_starts.push_back(i + 1);
    total_ += s->bytes.size();
    if (id) *id = s->id;
    sources_.push_back(std::move(s));
    return Error::None;
}

const SourceSnapshot* SourceSet::find(SourceId id) const noexcept {
    if (id == 0 || id > sources_.size()) return nullptr;
    return sources_[id - 1].get();
}

Error SourceSet::check_span(const Span& span) const noexcept {
    const SourceSnapshot* s = find(span.source);
    if (!s) return Error::Mismatch;
    if (span.version != s->digest) return Error::StaleSnapshot;
    if (!(span.begin < span.end) || span.end > s->bytes.size()) return Error::Invariant;
    if (!utf8_boundary(s->bytes, span.begin) || !utf8_boundary(s->bytes, span.end)) return Error::InvalidEncoding;
    return Error::None;
}

Span SourceSet::lines(SourceId id, std::uint32_t first, std::uint32_t last) const noexcept {
    Span sp;
    const SourceSnapshot* s = find(id);
    if (!s) return sp;
    sp.source = id;
    sp.version = s->digest;
    const std::uint32_t n = s->line_count();
    first = std::max<std::uint32_t>(1, std::min(first, n));
    last = std::max(first, std::min(last, n));
    sp.begin = s->line_begin(first);
    sp.end = s->line_end(last);
    return sp;
}

std::string_view SourceSet::view(const Span& span) const noexcept {
    if (check_span(span) != Error::None) return {};
    const SourceSnapshot* s = find(span.source);
    return std::string_view(s->bytes).substr(static_cast<std::size_t>(span.begin),
                                             static_cast<std::size_t>(span.end - span.begin));
}

std::string sanitize_label(std::string_view name) {
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
    std::string out;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ' ') out.push_back(static_cast<char>(c));
        else out.push_back('_');
        if (out.size() >= 80) break;
    }
    return out.empty() ? std::string("source") : out;
}

Modality modality_from_name(std::string_view name) noexcept {
    const auto dot = name.find_last_of('.');
    if (dot == std::string_view::npos) return Modality::PlainText;
    std::string ext;
    for (const char c : name.substr(dot + 1)) ext.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "c" || ext == "h" || ext == "hpp" || ext == "hh" ||
        ext == "hxx" || ext == "inl" || ext == "ipp") return Modality::CxxText;
    if (ext == "md" || ext == "markdown") return Modality::Markdown;
    return Modality::PlainText;
}

// ---------------------------------------------------------------------------------------
// Segmentation: whole functions / blocks for code, headings and paragraphs for prose.
// ---------------------------------------------------------------------------------------
namespace {
std::string_view line_text(const SourceSnapshot& s, std::uint32_t line) {
    const auto b = s.line_begin(line), e = s.line_end(line);
    std::string_view v = std::string_view(s.bytes).substr(static_cast<std::size_t>(b), static_cast<std::size_t>(e - b));
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) v.remove_suffix(1);
    return v;
}
std::string_view trim(std::string_view v) {
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.remove_suffix(1);
    return v;
}
bool is_heading(std::string_view t) { return !t.empty() && t.front() == '#'; }

std::string heading_text(std::string_view t, std::size_t max) {
    while (!t.empty() && (t.front() == '#' || t.front() == ' ')) t.remove_prefix(1);
    std::string out(t.substr(0, core::utf8_floor(t, max)));
    return out;
}
} // namespace

Error segment(const SourceSet& sources, const SegmentLimits& limits, std::vector<InputUnit>& out) {
    out.clear();
    if (limits.max_unit_bytes < 64 || limits.max_unit_bytes > 3600) return Error::InputLimit;
    UnitId next = 1;
    for (const auto& sp : sources.all()) {
        const SourceSnapshot& s = *sp;
        const std::uint32_t n = s.line_count();
        if (n == 0) continue;
        std::vector<std::uint32_t> depth_end;   // brace depth (excluding namespaces) after each line
        std::vector<std::uint32_t> depth_start;
        if (s.modality == Modality::CxxText) cxx_line_depths(s.bytes, s.line_starts, depth_start, depth_end);
        // Cut preference AFTER `line`: 2 = strong (end of a top-level block / before a heading),
        // 1 = weak (blank line, top-level statement), 0 = not a good place.
        auto preferred = [&](std::uint32_t line) -> int {
            const std::string_view t = trim(line_text(s, line));
            if (s.modality == Modality::CxxText) {
                if (depth_end[line - 1] != 0) return 0;
                if (!t.empty() && t.back() == '}') return 2;
                if (t.size() >= 2 && t.compare(t.size() - 2, 2, "};") == 0) return 2;
                return (t.empty() || t.back() == ';' || t.front() == '#') ? 1 : 0;
            }
            if (line < n && is_heading(trim(line_text(s, line + 1)))) return 2;
            return t.empty() ? 1 : 0;
        };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;   // [first,last] lines
        std::vector<bool> fragments;
        std::vector<Span> fragment_spans;
        auto bytes_of = [&](std::uint32_t a, std::uint32_t b) { return s.line_end(b) - s.line_begin(a); };
        std::uint32_t start = 1, strong = 0, weak = 0, i = 1;
        while (i <= n) {
            const std::uint64_t lb = bytes_of(i, i);
            if (lb > limits.max_unit_bytes) {                          // overlong single line
                if (i > start) { ranges.push_back({start, i - 1}); fragments.push_back(false); fragment_spans.push_back({}); }
                std::uint64_t at = s.line_begin(i);
                const std::uint64_t end = s.line_end(i);
                while (at < end) {
                    const std::string_view rest = std::string_view(s.bytes).substr(static_cast<std::size_t>(at), static_cast<std::size_t>(end - at));
                    std::uint64_t take = core::utf8_floor(rest, static_cast<std::size_t>(limits.max_unit_bytes));
                    if (take == 0) take = std::min<std::uint64_t>(rest.size(), 4);   // cannot happen for valid UTF-8
                    ranges.push_back({i, i});
                    fragments.push_back(true);
                    fragment_spans.push_back({s.id, s.digest, at, at + take});
                    at += take;
                }
                start = i + 1; strong = weak = 0; ++i;
                continue;
            }
            if (i > start && bytes_of(start, i) > limits.max_unit_bytes) {
                std::uint32_t cut = i - 1;
                const auto fills = [&](std::uint32_t at) { return at >= start && at < i && bytes_of(start, at) * 4 >= limits.max_unit_bytes; };
                if (fills(strong)) cut = strong;
                else if (fills(weak)) cut = weak;
                ranges.push_back({start, cut}); fragments.push_back(false); fragment_spans.push_back({});
                start = cut + 1;
                strong = weak = 0;
                for (std::uint32_t j = start; j < i; ++j) {
                    const int p = preferred(j);
                    if (p == 2) strong = j; else if (p == 1) weak = j;
                }
                continue;
            }
            const int p = preferred(i);
            if (p == 2) strong = i; else if (p == 1) weak = i;
            ++i;
        }
        if (start <= n) { ranges.push_back({start, n}); fragments.push_back(false); fragment_spans.push_back({}); }

        std::string current_heading;
        std::uint32_t heading_scan = 1;
        for (std::size_t k = 0; k < ranges.size(); ++k) {
            InputUnit u;
            u.id = next++;
            u.source = s.id;
            u.first_line = ranges[k].first;
            u.last_line = ranges[k].second;
            u.fragment = fragments[k];
            u.core = u.fragment ? fragment_spans[k] : sources.lines(s.id, u.first_line, u.last_line);
            if (!u.fragment && k > 0 && !fragments[k - 1] && u.first_line > 1) {
                std::uint32_t ofirst = u.first_line > 2 ? u.first_line - 2 : 1;
                if (ofirst < ranges[k - 1].first) ofirst = ranges[k - 1].first;
                while (ofirst < u.first_line && bytes_of(ofirst, u.first_line - 1) > limits.overlap_bytes) ++ofirst;
                if (ofirst < u.first_line) u.overlap = sources.lines(s.id, ofirst, u.first_line - 1);
            }
            if (s.modality == Modality::CxxText) {
                for (std::uint32_t l = u.first_line; l <= u.last_line; ++l) {
                    const auto t = trim(line_text(s, l));
                    if (!t.empty()) { u.heading = heading_text(t, 60); break; }
                }
            } else {
                for (; heading_scan <= u.first_line; ++heading_scan) {
                    const auto t = trim(line_text(s, heading_scan));
                    if (is_heading(t)) current_heading = heading_text(t, 60);
                }
                u.heading = current_heading;
            }
            out.push_back(std::move(u));
            if (out.size() > 1024) return Error::InputLimit;           // runaway guard
        }
    }
    return out.empty() ? Error::NoEvidence : Error::None;
}

// ---------------------------------------------------------------------------------------
// Lexical survey
// ---------------------------------------------------------------------------------------
namespace {
bool ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
const std::set<std::string>& non_calls() {
    static const std::set<std::string> k = {
        "if", "for", "while", "switch", "return", "sizeof", "alignof", "decltype", "catch",
        "static_assert", "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast",
        "new", "delete", "throw", "typeid", "noexcept", "defined", "operator", "template",
        "using", "case", "do", "else", "assert", "alignas", "requires", "co_return", "co_await",
        "main", "int", "char", "void", "bool", "float", "double", "long", "short", "unsigned",
        "signed", "auto", "const", "constexpr", "explicit", "inline", "static", "virtual"};
    return k;
}
bool return_like(std::string_view tok) {
    return tok == "return" || tok == "throw" || tok == "else" || tok == "case" || tok == "co_return" || tok == "do";
}
} // namespace

std::vector<SymbolSite> survey_cxx(const SourceSet& sources) {
    std::vector<SymbolSite> sites;
    for (const auto& sp : sources.all()) {
        const SourceSnapshot& s = *sp;
        if (s.modality != Modality::CxxText) continue;
        std::vector<std::uint32_t> depth_start, depth_end;
        cxx_line_depths(s.bytes, s.line_starts, depth_start, depth_end);
        const std::string code = cxx_blank_literals(s.bytes);
        const std::uint32_t n = s.line_count();
        std::size_t per_source = 0;
        for (std::uint32_t line = 1; line <= n && per_source < 2000; ++line) {
            const std::size_t b = static_cast<std::size_t>(s.line_begin(line));
            const std::size_t e = static_cast<std::size_t>(s.line_end(line));
            const std::string_view c = std::string_view(code).substr(b, e - b);
            const std::uint32_t depth = depth_start[line - 1];
            // struct/class/enum/union Name
            for (const char* kw : {"struct ", "class ", "enum ", "union "}) {
                const std::size_t at = c.find(kw);
                if (at == std::string_view::npos || depth != 0 || (at > 0 && ident_char(c[at - 1]))) continue;
                std::size_t p = at + std::char_traits<char>::length(kw);
                while (p < c.size() && c[p] == ' ') ++p;
                if (c.compare(p, 6, "class ") == 0) p += 6;
                std::size_t q = p;
                while (q < c.size() && ident_char(c[q])) ++q;
                if (q == p) continue;
                const std::string name(c.substr(p, q - p));
                const std::size_t semi = c.find(';', q), brace = c.find('{', q);
                const SiteKind kind = brace != std::string_view::npos && (semi == std::string_view::npos || brace < semi)
                                          ? SiteKind::Definition : (semi != std::string_view::npos ? SiteKind::Declaration : SiteKind::Definition);
                sites.push_back({name, s.id, line, kind});
                ++per_source;
            }
            // identifier followed by '('
            for (std::size_t p = 0; p < c.size(); ++p) {
                if (c[p] != '(') continue;
                std::size_t q = p;
                while (q > 0 && c[q - 1] == ' ') --q;
                std::size_t r = q;
                while (r > 0 && ident_char(c[r - 1])) --r;
                if (r == q || std::isdigit(static_cast<unsigned char>(c[r]))) continue;
                const std::string name(c.substr(r, q - r));
                if (non_calls().count(name)) continue;
                std::size_t pp = r;
                while (pp > 0 && c[pp - 1] == ' ') --pp;
                const bool member = (pp > 0 && c[pp - 1] == '.') || (pp > 1 && c[pp - 1] == '>' && c[pp - 2] == '-');
                if (member) continue;
                std::size_t tb = pp;
                while (tb > 0 && ident_char(c[tb - 1])) --tb;
                const std::string_view prev_tok = c.substr(tb, pp - tb);
                const bool typed_prefix = pp > 0 && (ident_char(c[pp - 1]) || c[pp - 1] == '*' || c[pp - 1] == '&' ||
                                                     c[pp - 1] == '>' || c[pp - 1] == ':') && !return_like(prev_tok);
                if (depth == 0) {
                    if (!typed_prefix || (pp > 0 && c[pp - 1] == ':' && pp > 1 && c[pp - 2] == ':' && tb == pp)) continue;
                    // Declaration or definition: the first ';' or '{' after the closing ')'.
                    std::size_t at = b + p;
                    int paren = 0;
                    SiteKind kind = SiteKind::Declaration;
                    const std::size_t limit = std::min(code.size(), at + 600);
                    for (; at < limit; ++at) {
                        const char ch = code[at];
                        if (ch == '(') ++paren;
                        else if (ch == ')') --paren;
                        else if (paren == 0 && ch == '{') { kind = SiteKind::Definition; break; }
                        else if (paren == 0 && (ch == ';' || ch == '=')) { kind = SiteKind::Declaration; break; }
                    }
                    sites.push_back({name, s.id, line, kind});
                    ++per_source;
                } else if (!typed_prefix) {
                    sites.push_back({name, s.id, line, SiteKind::Use});
                    ++per_source;
                }
            }
        }
    }
    // Dedup (name, source, line, kind), stable.
    std::set<std::tuple<std::string, SourceId, std::uint32_t, int>> seen;
    std::vector<SymbolSite> out;
    for (auto& x : sites)
        if (seen.insert({x.name, x.source, x.line, static_cast<int>(x.kind)}).second) out.push_back(std::move(x));
    return out;
}

namespace {
std::string normalise(std::string_view v) {
    std::string out;
    bool space = false;
    for (const char ch : v) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == ' ' || c == '\t') { space = !out.empty(); continue; }
        if (space) { out.push_back(' '); space = false; }
        out.push_back(static_cast<char>(c < 0x80 ? std::tolower(c) : c));
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    return out;
}
bool literal_like(std::string_view v) {
    if (v.empty()) return false;
    const char c = v.front();
    return std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '"' || c == '\'' || v == "true" || v == "false";
}
} // namespace

std::vector<KeyFact> survey_facts(const SourceSet& sources) {
    std::vector<KeyFact> facts;
    for (const auto& sp : sources.all()) {
        const SourceSnapshot& s = *sp;
        const std::uint32_t n = s.line_count();
        std::vector<std::uint32_t> depth_start, depth_end;
        std::string code;
        if (s.modality == Modality::CxxText) {
            cxx_line_depths(s.bytes, s.line_starts, depth_start, depth_end);
            code = cxx_blank_literals(s.bytes);
        }
        for (std::uint32_t line = 1; line <= n && facts.size() < 4000; ++line) {
            const std::string_view t = trim(line_text(s, line));
            if (t.empty()) continue;
            if (s.modality == Modality::CxxText) {
                if (depth_start[line - 1] != 0) continue;
                if (t.rfind("#define ", 0) == 0) {
                    std::string_view rest = trim(t.substr(8));
                    std::size_t q = 0;
                    while (q < rest.size() && ident_char(rest[q])) ++q;
                    const std::string name(rest.substr(0, q));
                    const std::string_view value = trim(rest.substr(q));
                    if (!name.empty() && literal_like(value) && value.size() <= 60) facts.push_back({name, normalise(value), s.id, line});
                    continue;
                }
                const std::size_t b = static_cast<std::size_t>(s.line_begin(line));
                const std::size_t e = static_cast<std::size_t>(s.line_end(line));
                const std::string_view c = std::string_view(code).substr(b, e - b);
                const std::size_t eq = c.find('=');
                const std::size_t semi = c.rfind(';');
                if (eq == std::string_view::npos || semi == std::string_view::npos || semi < eq || eq == 0) continue;
                if (c[eq + 1] == '=' || c[eq - 1] == '<' || c[eq - 1] == '>' || c[eq - 1] == '!' || c[eq - 1] == '=') continue;
                std::size_t q = eq;
                while (q > 0 && c[q - 1] == ' ') --q;
                std::size_t r = q;
                while (r > 0 && ident_char(c[r - 1])) --r;
                if (r == q || r == 0) continue;                    // needs a type before the name
                const std::string name(c.substr(r, q - r));
                const std::string_view orig = std::string_view(s.bytes).substr(b, e - b);
                const std::string_view value = trim(orig.substr(eq + 1, semi - eq - 1));
                if (literal_like(value) && value.size() <= 60) facts.push_back({name, normalise(value), s.id, line});
            } else {
                std::string_view u = t;
                if (u.size() > 2 && (u.compare(0, 2, "- ") == 0 || u.compare(0, 2, "* ") == 0)) u.remove_prefix(2);
                const std::size_t colon = u.find(':');
                if (colon == std::string_view::npos || colon < 2 || colon > 40) continue;
                if (u.compare(colon, 3, "://") == 0) continue;
                const std::string_view key = trim(u.substr(0, colon));
                if (key.empty() || !std::isalpha(static_cast<unsigned char>(key.front()))) continue;
                bool ok = true;
                for (const char ch : key) if (!(ident_char(ch) || ch == ' ' || ch == '-')) { ok = false; break; }
                const std::string_view value = trim(u.substr(colon + 1));
                if (!ok || value.empty() || value.size() > 80) continue;
                facts.push_back({normalise(key), normalise(value), s.id, line});
            }
        }
    }
    return facts;
}

} // namespace nanshe::bicp
