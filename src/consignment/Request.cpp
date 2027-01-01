// VCCC-RCM 1 request side and the Nanshe request ledger. Grammar and limits follow VCCC's
// published manifest.cpp exactly; Nanshe keeps its own implementation (no VCCC code linked).
#include <consignment/Consignment.h>
#include <set>
#include <sstream>

namespace nanshe::consignment {

std::string to_hex(const Digest& d) {
    static const char* x = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (const auto b : d) { out.push_back(x[b >> 4]); out.push_back(x[b & 15]); }
    return out;
}

bool from_hex(std::string_view hex, Digest& out) noexcept {
    if (hex.size() != 64) return false;
    for (std::size_t i = 0; i < 32; ++i) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            const char c = hex[2 * i + static_cast<std::size_t>(k)];
            int n;
            if (c >= '0' && c <= '9') n = c - '0';
            else if (c >= 'a' && c <= 'f') n = c - 'a' + 10;
            else return false;                         // lowercase only, as VCCC writes it
            v = v * 16 + n;
        }
        out[i] = static_cast<std::uint8_t>(v);
    }
    return true;
}

namespace {
bool printable_ascii(std::string_view s) noexcept {
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}
bool parse_id(const std::string& s, std::uint64_t& out) noexcept {
    if (s.empty() || s.size() > 19 || s[0] == '0') return false;
    std::uint64_t v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (v > (kMaxId - d) / 10) return false;
        v = v * 10 + d;
    }
    if (v == 0 || v > kMaxId) return false;
    out = v;
    return true;
}
std::vector<std::string> split(const std::string& line) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (true) {
        const std::size_t next = line.find(' ', at);
        out.push_back(line.substr(at, next == std::string::npos ? std::string::npos : next - at));
        if (next == std::string::npos) break;
        at = next + 1;
    }
    return out;
}
bool safe_local_path(const std::string& p, std::string& why) {
    if (p.empty() || p.size() > kMaxLocalPathBytes) { why = "local path is empty or longer than 255 bytes"; return false; }
    if (p.front() == '/') { why = "local path must be relative to the approved source folder"; return false; }
    std::size_t parts = 0, at = 0;
    while (at <= p.size()) {
        const std::size_t end = std::min(p.find('/', at), p.size());
        const std::string part = p.substr(at, end - at);
        if (part.empty()) { why = "local path has an empty part"; return false; }
        if (part == "." || part == "..") { why = "local path must not contain . or .. parts"; return false; }
        if (part.front() == '.') { why = "local path parts must not start with a dot"; return false; }
        for (const char c : part)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
                why = "local path may contain only letters, digits, '.', '_', '-' and '/'";
                return false;
            }
        if (++parts > kMaxPathComponents) { why = "local path has more than 16 parts"; return false; }
        at = end + 1;
    }
    return true;
}
} // namespace

bool allowed_mime(std::string_view mime) noexcept {
    return mime == "text/plain" || mime == "text/markdown" || mime == "text/csv" || mime == "application/json" ||
           mime == "image/png" || mime == "application/pdf";
}
bool text_mime(std::string_view mime) noexcept {
    return mime == "text/plain" || mime == "text/markdown" || mime == "text/csv" || mime == "application/json";
}

bool validate_request(const ResearchRequest& m, std::string& error) {
    if (m.manifest_id == 0 || m.manifest_id > kMaxId) { error = "manifest id must be 1 to 2^63-1"; return false; }
    if (m.correlation == 0 || m.correlation > kMaxId) { error = "correlation id must be 1 to 2^63-1"; return false; }
    if (m.purpose.empty() || m.purpose.size() > kMaxPurposeBytes || !printable_ascii(m.purpose) ||
        m.purpose.front() == ' ' || m.purpose.back() == ' ' || m.purpose.find("  ") != std::string::npos) {
        error = "purpose must be 1 to 200 printable ASCII characters, single-spaced"; return false;
    }
    if (m.items.empty() || m.items.size() > kMaxItems) { error = "a request has 1 to 16 items"; return false; }
    std::set<std::uint64_t> ids;
    std::set<std::string> sources;
    std::uint64_t total = 0;
    for (const RequestItem& item : m.items) {
        const std::string at = "item " + std::to_string(item.id) + ": ";
        if (item.id == 0 || item.id > kMaxId) { error = "item id must be 1 to 2^63-1"; return false; }
        if (!ids.insert(item.id).second) { error = at + "duplicate item id"; return false; }
        if (item.max_bytes == 0 || item.max_bytes > kMaxItemBytes) { error = at + "max bytes must be 1 to 1048576"; return false; }
        total += item.max_bytes;
        if (!allowed_mime(item.mime)) { error = at + "MIME type is not one VCCC-RCM 1 accepts"; return false; }
        std::string why;
        if (!item.https) {
            if (!safe_local_path(item.reference, why)) { error = at + why; return false; }
        } else {
            if (item.reference.empty() || item.reference.size() > 2048 || !printable_ascii(item.reference) ||
                item.reference.find(' ') != std::string::npos) { error = at + "https reference is malformed"; return false; }
            if (item.pinned) { error = at + "sha256= is accepted on local items only"; return false; }
        }
        if (!sources.insert(item.source_key()).second) { error = at + "duplicate source"; return false; }
    }
    if (total > kMaxDeclaredTotalBytes) { error = "declared item sizes exceed 8 MiB in all"; return false; }
    return true;
}

std::string canonical_manifest(const ResearchRequest& m) {
    std::ostringstream s;
    s << "VCCC-RCM 1\nmanifest " << m.manifest_id << "\ncorrelation " << m.correlation << "\npurpose " << m.purpose << "\n";
    for (const RequestItem& i : m.items) {
        s << "item " << i.id << ' ' << i.max_bytes << ' ' << i.mime << ' ' << (i.https ? "https " : "local ") << i.reference;
        if (i.pinned) s << " sha256=" << to_hex(*i.pinned);
        s << '\n';
    }
    return s.str();
}

Digest manifest_digest(const ResearchRequest& m) {
    const std::string t = canonical_manifest(m);
    return salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(t.data()), t.size());
}

bool parse_manifest(const std::string& text, ResearchRequest& out, std::string& error) {
    out = ResearchRequest{};
    if (text.size() > kMaxManifestTextBytes) { error = "manifest text is larger than 64 KiB"; return false; }
    if (text.empty() || text.back() != '\n') { error = "manifest text must end with a line feed"; return false; }
    ResearchRequest m;
    std::size_t at = 0, number = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        const std::string where = "line " + std::to_string(number) + ": ";
        if (line.empty() || !printable_ascii(line)) { error = where + "blank line or a character other than printable ASCII"; return false; }
        if (line.front() == ' ' || line.back() == ' ' || line.find("  ") != std::string::npos) { error = where + "fields must be separated by single spaces"; return false; }
        const std::vector<std::string> f = split(line);
        if (number == 1) {
            if (line != "VCCC-RCM 1") { error = where + "expected \"VCCC-RCM 1\" (unknown format or version)"; return false; }
        } else if (number == 2) {
            if (f.size() != 2 || f[0] != "manifest" || !parse_id(f[1], m.manifest_id)) { error = where + "expected \"manifest <id>\""; return false; }
        } else if (number == 3) {
            if (f.size() != 2 || f[0] != "correlation" || !parse_id(f[1], m.correlation)) { error = where + "expected \"correlation <id>\""; return false; }
        } else if (number == 4) {
            if (line.compare(0, 8, "purpose ") != 0) { error = where + "expected \"purpose <text>\""; return false; }
            m.purpose = line.substr(8);
        } else {
            if (f[0] != "item" || f.size() < 6 || f.size() > 7) { error = where + "expected an item line"; return false; }
            if (m.items.size() == kMaxItems) { error = where + "more than 16 items"; return false; }
            RequestItem item;
            std::uint64_t size = 0;
            if (!parse_id(f[1], item.id)) { error = where + "bad item id"; return false; }
            if (!parse_id(f[2], size) || size > kMaxItemBytes) { error = where + "max bytes must be 1 to 1048576"; return false; }
            item.max_bytes = static_cast<std::uint32_t>(size);
            item.mime = f[3];
            if (f[4] == "local") item.https = false;
            else if (f[4] == "https") item.https = true;
            else { error = where + "source kind must be local or https"; return false; }
            item.reference = f[5];
            if (f.size() == 7) {
                Digest d{};
                if (f[6].compare(0, 7, "sha256=") != 0 || !from_hex(f[6].substr(7), d)) { error = where + "expected sha256=<64 lowercase hex digits>"; return false; }
                item.pinned = d;
            }
            m.items.push_back(item);
        }
    }
    if (number < 5) { error = "manifest has no items"; return false; }
    if (!validate_request(m, error)) return false;
    if (canonical_manifest(m) != text) { error = "manifest text is not in canonical form"; return false; }
    out = m;
    return true;
}

std::vector<Proposal> parse_need_proposals(std::string_view text, std::size_t max) {
    std::vector<Proposal> out;
    std::size_t at = 0;
    while (at < text.size() && out.size() < max) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(at, end - at));
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        std::size_t lead = 0;
        while (lead < line.size() && (line[lead] == ' ' || line[lead] == '-' || line[lead] == '*')) ++lead;
        line = line.substr(lead);
        if (line.compare(0, 5, "NEED ") != 0) continue;
        const auto f = split(line);
        if (f.size() != 4 || (f[1] != "local" && f[1] != "https")) continue;
        RequestItem probe;
        probe.id = 1;
        probe.max_bytes = 1;
        probe.mime = f[3];
        probe.https = f[1] == "https";
        probe.reference = f[2];
        ResearchRequest r;
        r.manifest_id = 1;
        r.correlation = 1;
        r.purpose = "probe";
        r.items.push_back(probe);
        std::string error;
        if (!validate_request(r, error)) continue;             // malformed proposals are dropped
        bool dup = false;
        for (const auto& p : out) dup = dup || (p.https == probe.https && p.reference == probe.reference);
        if (!dup) out.push_back({probe.https, probe.reference, probe.mime});
    }
    return out;
}

bool RequestLedger::issue(const ResearchRequest& r, std::string& error) {
    if (!validate_request(r, error)) return false;
    const Digest d = manifest_digest(r);
    if (entries_.count(d)) { error = "this exact manifest was already issued"; return false; }
    for (const auto& kv : entries_)
        if (kv.second.request.correlation == r.correlation) { error = "correlation id already used by another request"; return false; }
    entries_[d] = Entry{r, RequestState::Issued, {}};
    return true;
}
const ResearchRequest* RequestLedger::find(const Digest& m) const {
    const auto it = entries_.find(m);
    return it == entries_.end() ? nullptr : &it->second.request;
}
std::optional<RequestState> RequestLedger::state(const Digest& m) const {
    const auto it = entries_.find(m);
    if (it == entries_.end()) return std::nullopt;
    return it->second.state;
}
std::optional<Digest> RequestLedger::admitted_fingerprint(const Digest& m) const {
    const auto it = entries_.find(m);
    if (it == entries_.end() || it->second.state != RequestState::Admitted) return std::nullopt;
    return it->second.fingerprint;
}
void RequestLedger::mark_admitted(const Digest& m, const Digest& fp) {
    const auto it = entries_.find(m);
    if (it != entries_.end()) { it->second.state = RequestState::Admitted; it->second.fingerprint = fp; }
}
void RequestLedger::mark_refused(const Digest& m) {
    const auto it = entries_.find(m);
    if (it != entries_.end() && it->second.state == RequestState::Issued) it->second.state = RequestState::Refused;
}
std::vector<Digest> RequestLedger::digests() const {
    std::vector<Digest> out;
    for (const auto& kv : entries_) out.push_back(kv.first);
    return out;
}

} // namespace nanshe::consignment
