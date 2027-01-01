// BICP RAM-only checked intermediate artifacts and the untrusted stage-reply parser.
#include <bicp/Bicp.h>
#include <algorithm>
#include <cctype>
#include <optional>

namespace nanshe::bicp {

namespace {
void put_u64(std::string& o, std::uint64_t v) {
    for (int i = 7; i >= 0; --i) o.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
void put_bytes(std::string& o, std::string_view b) {
    put_u64(o, b.size());
    o.append(b.data(), b.size());
}
} // namespace

Digest canonical_digest(const Artifact& a) {
    std::string o = "NANSHE-BICP-ARTIFACT-1";
    put_u64(o, a.task);
    put_u64(o, a.stage);
    put_u64(o, static_cast<std::uint64_t>(a.phase));
    o.append(reinterpret_cast<const char*>(a.epoch.data()), a.epoch.size());
    put_u64(o, a.units.size());
    for (const auto u : a.units) put_u64(o, u);
    put_u64(o, static_cast<std::uint64_t>(a.outcome));
    put_u64(o, static_cast<std::uint64_t>(a.stop));
    put_u64(o, a.rejected);
    put_u64(o, a.observations.size());
    for (const auto& ob : a.observations) {
        put_u64(o, static_cast<std::uint64_t>(ob.kind));
        put_u64(o, ob.cites.size());
        for (const auto& c : ob.cites) {
            put_u64(o, c.source);
            o.append(reinterpret_cast<const char*>(c.version.data()), c.version.size());
            put_u64(o, c.begin);
            put_u64(o, c.end);
        }
        put_bytes(o, ob.text);
    }
    return sha256(o);
}

std::uint64_t artifact_bytes(const Artifact& a) noexcept {
    std::uint64_t n = sizeof(Artifact) + a.units.size() * sizeof(UnitId);
    for (const auto& ob : a.observations) n += sizeof(Observation) + ob.text.size() + ob.cites.size() * sizeof(Span);
    return n;
}

ArtifactStore::ArtifactStore(TaskId task, const Digest& epoch, std::uint64_t quota_bytes)
    : task_(task), epoch_(epoch), quota_(quota_bytes) {}

Error ArtifactStore::put(Artifact a, const SourceSet& sources) {
    if (a.task != task_ || a.epoch != epoch_) return Error::Mismatch;
    if (canonical_digest(a) != a.digest) return Error::Corrupt;
    for (const auto& it : items_) if (it->stage == a.stage) return Error::Invariant;
    for (const auto& ob : a.observations) {
        if (ob.text.empty() || !core::valid_utf8(ob.text)) return Error::Corrupt;
        if (ob.cites.empty()) return Error::Corrupt;          // every observation keeps its provenance
        for (const auto& c : ob.cites) {
            const Error e = sources.check_span(c);
            if (e != Error::None) return e;                   // stale or mismatched snapshot
        }
    }
    const std::uint64_t size = artifact_bytes(a);
    if (bytes_ + size > quota_) return Error::Budget;
    bytes_ += size;
    items_.push_back(std::make_shared<const Artifact>(std::move(a)));
    return Error::None;
}

std::shared_ptr<const Artifact> ArtifactStore::get(StageId stage) const {
    for (const auto& it : items_) if (it->stage == stage) return it;
    return nullptr;
}

std::size_t ArtifactStore::erase_source(SourceId source) {
    std::size_t erased = 0;
    for (auto it = items_.begin(); it != items_.end();) {
        bool cites = false;
        for (const auto& ob : (*it)->observations)
            for (const auto& c : ob.cites) cites = cites || c.source == source;
        if (cites) { bytes_ -= std::min(bytes_, artifact_bytes(**it)); it = items_.erase(it); ++erased; }
        else ++it;
    }
    return erased;
}

// ---------------------------------------------------------------------------------------
// Untrusted stage-reply parser
// ---------------------------------------------------------------------------------------
namespace {
std::string_view trim(std::string_view v) {
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r')) v.remove_suffix(1);
    return v;
}
bool starts_with_word(std::string_view v, std::string_view w) {
    if (v.size() < w.size()) return false;
    for (std::size_t i = 0; i < w.size(); ++i)
        if (std::toupper(static_cast<unsigned char>(v[i])) != static_cast<unsigned char>(w[i])) return false;
    return v.size() == w.size() || !(std::isalnum(static_cast<unsigned char>(v[w.size()])) || v[w.size()] == '_');
}
bool read_number(std::string_view& v, std::uint32_t& out) {
    std::size_t i = 0;
    std::uint64_t n = 0;
    while (i < v.size() && std::isdigit(static_cast<unsigned char>(v[i])) && i < 7) { n = n * 10 + static_cast<std::uint64_t>(v[i] - '0'); ++i; }
    if (i == 0) return false;
    v.remove_prefix(i);
    out = static_cast<std::uint32_t>(n);
    return true;
}
// Optional "S<k>" then "L<a>[-L<b>|-<b>]" or "lines a-b". Returns false only on malformed refs.
struct Ref { std::uint32_t source = 0, first = 0, last = 0; };
bool read_ref(std::string_view& v, Ref& ref) {
    v = trim(v);
    if (v.size() >= 2 && (v[0] == 'S' || v[0] == 's') && std::isdigit(static_cast<unsigned char>(v[1]))) {
        v.remove_prefix(1);
        if (!read_number(v, ref.source)) return false;
        v = trim(v);
    }
    std::string_view w = v;
    if (w.size() >= 2 && (w[0] == 'L' || w[0] == 'l') && std::isdigit(static_cast<unsigned char>(w[1]))) w.remove_prefix(1);
    else if (starts_with_word(w, "LINES")) { w.remove_prefix(5); w = trim(w); }
    else if (starts_with_word(w, "LINE")) { w.remove_prefix(4); w = trim(w); }
    else return true;                                        // no line reference
    if (!read_number(w, ref.first)) return false;
    ref.last = ref.first;
    if (!w.empty() && w[0] == '-') {
        w.remove_prefix(1);
        if (!w.empty() && (w[0] == 'L' || w[0] == 'l')) w.remove_prefix(1);
        if (!read_number(w, ref.last)) return false;
    }
    if (ref.last < ref.first) return false;
    v = w;
    return true;
}
std::string_view strip_quotes(std::string_view t) {
    t = trim(t);
    for (int pass = 0; pass < 2 && t.size() >= 2; ++pass) {
        const char a = t.front(), b = t.back();
        if ((a == '"' && b == '"') || (a == '\'' && b == '\'') || (a == '`' && b == '`')) t = trim(t.substr(1, t.size() - 2));
    }
    return t;
}
// Intersection of the cited lines with a span the stage read; empty when there is none.
std::optional<Span> resolve(const SourceSet& sources, const std::vector<Span>& allowed, const Ref& ref) {
    std::optional<Span> found;
    for (const auto& a : allowed) {
        if (ref.source != 0 && a.source != ref.source) continue;
        const SourceSnapshot* s = sources.find(a.source);
        if (!s) continue;
        const Span lines = sources.lines(a.source, ref.first, ref.last);
        if (lines.begin >= lines.end || ref.first > s->line_count()) continue;
        const std::uint64_t b = std::max(lines.begin, a.begin), e = std::min(lines.end, a.end);
        if (b >= e) continue;
        if (found && found->source != a.source) return std::nullopt;   // ambiguous without "S<k>"
        if (!found) found = Span{a.source, a.version, b, e};
        else { found->begin = std::min(found->begin, b); found->end = std::max(found->end, e); }
    }
    return found;
}
std::string bounded(std::string_view t, std::size_t max) {
    return std::string(t.substr(0, core::utf8_floor(t, max)));
}
} // namespace

std::vector<Observation> parse_observations(std::string_view body, const SourceSet& sources,
                                            const std::vector<Span>& allowed,
                                            const ParseLimits& limits, std::uint32_t* rejected) {
    std::vector<Observation> out;
    std::uint32_t refused = 0, lines = 0;
    std::string free_text;
    std::size_t pos = 0;
    while (pos <= body.size() && lines < limits.max_lines) {
        std::size_t eol = body.find('\n', pos);
        if (eol == std::string_view::npos) eol = body.size();
        std::string_view line = trim(body.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty()) { if (eol == body.size()) break; continue; }
        ++lines;
        if (line.size() > 2 && (line.compare(0, 2, "- ") == 0 || line.compare(0, 2, "* ") == 0)) line = trim(line.substr(2));
        while (!line.empty() && line.front() == '*') line.remove_prefix(1);      // **OBS** markdown
        Knowledge kind = Knowledge::Interpretation;
        bool tagged = true;
        if (starts_with_word(line, "OBS")) { kind = Knowledge::Observation; line.remove_prefix(3); }
        else if (starts_with_word(line, "OBSERVATION")) { kind = Knowledge::Observation; line.remove_prefix(11); }
        else if (starts_with_word(line, "QUOTE")) { kind = Knowledge::LiteralQuote; line.remove_prefix(5); }
        else if (starts_with_word(line, "UNKNOWN")) { kind = Knowledge::Unknown; line.remove_prefix(7); }
        else if (starts_with_word(line, "CONFLICT")) { kind = Knowledge::Conflict; line.remove_prefix(8); }
        else tagged = false;
        if (!tagged) {
            if (line.front() == '/' || line.front() == '!' || line.compare(0, 2, "$ ") == 0) { ++refused; continue; }   // command-like
            if (free_text.size() < limits.max_free_bytes) {
                if (!free_text.empty()) free_text.push_back(' ');
                free_text += bounded(line, limits.max_free_bytes - free_text.size());
            }
            continue;
        }
        while (!line.empty() && line.front() == '*') line.remove_prefix(1);
        Ref ref;
        if (!read_ref(line, ref)) { ++refused; continue; }
        line = trim(line);
        if (!line.empty() && (line.front() == ':' || line.front() == '-')) line = trim(line.substr(1));
        std::string_view text = line;
        if (text.empty() || text.front() == '/') { ++refused; continue; }
        Observation ob;
        ob.kind = kind;
        if (ref.first != 0) {
            const auto span = resolve(sources, allowed, ref);
            if (!span) { ++refused; continue; }                          // cites unread lines
            if (kind == Knowledge::LiteralQuote) {
                const std::string_view q = strip_quotes(text);
                const std::string_view cited = sources.view(*span);
                if (q.empty() || cited.find(q) == std::string_view::npos) { ++refused; continue; }
                text = q;
            }
            ob.cites.push_back(*span);
        } else {
            if (kind == Knowledge::LiteralQuote) {
                // An unlocated quote is accepted only if it occurs in exactly one read span.
                const std::string_view q = strip_quotes(text);
                std::optional<Span> where;
                bool ambiguous = false;
                for (const auto& a : allowed) {
                    const auto v = sources.view(a);
                    const auto at = q.empty() ? std::string_view::npos : v.find(q);
                    if (at == std::string_view::npos) continue;
                    if (where) { ambiguous = true; break; }
                    where = Span{a.source, a.version, a.begin + at, a.begin + at + q.size()};
                }
                if (!where || ambiguous) { ++refused; continue; }
                text = q;
                ob.cites.push_back(*where);
            } else {
                ob.cites = allowed;                                       // the stage's own read spans
            }
        }
        ob.text = bounded(text, limits.max_line_bytes);
        if (ob.cites.empty() || ob.text.empty()) { ++refused; continue; }
        out.push_back(std::move(ob));
    }
    if (!free_text.empty() && !allowed.empty()) {
        Observation ob;
        ob.kind = Knowledge::Interpretation;
        ob.cites = allowed;
        ob.text = std::move(free_text);
        out.push_back(std::move(ob));
    }
    if (rejected) *rejected = refused;
    return out;
}

} // namespace nanshe::bicp
