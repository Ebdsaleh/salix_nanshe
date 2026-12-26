// Strict reader for VCCC's published "VCCC-RCR 1" consignment report (coordinator.cpp
// report()): fixed header order, one item line per manifest item, optional detail and
// provenance lines for the item just above, then "end". Everything is printable ASCII.
#include <consignment/Consignment.h>

namespace nanshe::consignment {

namespace {
bool printable(std::string_view s) noexcept {
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}
bool number(std::string_view s, std::uint64_t& out) noexcept {
    if (s.empty() || s.size() > 19 || (s.size() > 1 && s[0] == '0')) return false;
    std::uint64_t v = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<std::uint64_t>(c - '0');
    }
    out = v;
    return true;
}
bool field(std::string_view line, std::string_view key, std::string& value) {
    if (line.size() < key.size() + 1 || line.compare(0, key.size(), key) != 0 || line[key.size()] != ' ') return false;
    value = std::string(line.substr(key.size() + 1));
    return true;
}
bool keyed(std::string_view token, std::string_view key, std::string_view& value) {
    if (token.size() < key.size() || token.compare(0, key.size(), key) != 0) return false;
    value = token.substr(key.size());
    return true;
}
} // namespace

bool parse_report(const std::string& text, Report& out, std::string& error) {
    out = Report{};
    if (text.empty() || text.size() > 256 * 1024 || text.back() != '\n') { error = "report is empty, too large or not LF-terminated"; return false; }
    std::vector<std::string_view> lines;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = text.find('\n', at);
        lines.emplace_back(text.data() + at, end - at);
        at = end + 1;
    }
    for (std::size_t i = 0; i < lines.size(); ++i)
        if (!printable(lines[i])) { error = "line " + std::to_string(i + 1) + ": not printable ASCII"; return false; }
    if (lines.size() < 13 || lines[0] != "VCCC-RCR 1") { error = "expected \"VCCC-RCR 1\" (unknown report format or version)"; return false; }
    Report r;
    std::string v;
    const auto need = [&](std::size_t i, std::string_view key) {
        if (!field(lines[i], key, v)) { error = "line " + std::to_string(i + 1) + ": expected \"" + std::string(key) + " ...\""; return false; }
        return true;
    };
    if (!need(1, "manifest") || !number(v, r.manifest_id) || r.manifest_id == 0) { if (error.empty()) error = "bad manifest id"; return false; }
    if (!need(2, "correlation") || !number(v, r.correlation) || r.correlation == 0) { if (error.empty()) error = "bad correlation"; return false; }
    if (!need(3, "manifest-sha256") || !from_hex(v, r.manifest_sha256)) { if (error.empty()) error = "bad manifest-sha256"; return false; }
    // "approver " followed by nothing is VCCC's rendering of a missing approver: kept empty.
    if (lines[4] == "approver") r.approver.clear();
    else if (!need(4, "approver")) return false;
    else r.approver = v;
    if (!need(5, "purpose")) return false;
    r.purpose = v;
    if (!need(6, "inspector")) return false;
    r.inspector = v;
    if (!need(7, "source-adapter")) return false;
    r.source_adapter = v;
    if (!need(8, "started-utc-ms") || !number(v, r.started_ms)) { if (error.empty()) error = "bad started-utc-ms"; return false; }
    if (!need(9, "finished-utc-ms") || !number(v, r.finished_ms)) { if (error.empty()) error = "bad finished-utc-ms"; return false; }
    {
        const std::string_view s = lines[10];
        std::string_view a, b, c;
        const std::string_view p = "summary accepted=";
        if (s.compare(0, p.size(), p) != 0) { error = "line 11: expected summary"; return false; }
        const auto sp1 = s.find(' ', p.size()), sp2 = sp1 == std::string_view::npos ? sp1 : s.find(' ', sp1 + 1);
        if (sp1 == std::string_view::npos || sp2 == std::string_view::npos ||
            !keyed(s.substr(sp1 + 1, sp2 - sp1 - 1), "rejected=", b) || !keyed(s.substr(sp2 + 1), "indeterminate=", c)) {
            error = "line 11: malformed summary"; return false;
        }
        a = s.substr(p.size(), sp1 - p.size());
        if (!number(a, r.accepted) || !number(b, r.rejected) || !number(c, r.indeterminate)) { error = "line 11: malformed summary"; return false; }
    }
    if (lines.back() != "end") { error = "report does not end with \"end\""; return false; }
    for (std::size_t i = 11; i + 1 < lines.size(); ++i) {
        const std::string_view l = lines[i];
        const std::string where = "line " + std::to_string(i + 1) + ": ";
        if (l.compare(0, 5, "item ") == 0) {
            // item <id> <State> <reason> size=<n> sha256=<hex|-> mime=<mime> source=<rest>
            std::vector<std::string_view> f;
            std::size_t at = 5;
            for (int k = 0; k < 6; ++k) {
                const std::size_t sp = l.find(' ', at);
                if (sp == std::string_view::npos) { error = where + "malformed item line"; return false; }
                f.push_back(l.substr(at, sp - at));
                at = sp + 1;
            }
            ReportItem it;
            std::string_view size, sha, mime, source;
            if (!number(f[0], it.id) || it.id == 0 || !keyed(f[3], "size=", size) || !number(size, it.size) ||
                !keyed(f[4], "sha256=", sha) || !keyed(f[5], "mime=", mime) || !keyed(l.substr(at), "source=", source)) {
                error = where + "malformed item line"; return false;
            }
            it.state = std::string(f[1]);
            it.reason = std::string(f[2]);
            if (it.state != "Accepted" && it.state != "Rejected" && it.state != "Indeterminate") { error = where + "item state is not final"; return false; }
            if ((it.state == "Accepted") != (it.reason == "accepted")) { error = where + "state and reason disagree"; return false; }
            if (sha == "-") it.hashed = false;
            else if (from_hex(sha, it.sha256)) it.hashed = true;
            else { error = where + "bad sha256"; return false; }
            if (it.state == "Accepted" && !it.hashed) { error = where + "accepted item without a digest"; return false; }
            it.mime = std::string(mime);
            it.source = std::string(source);
            for (const auto& prev : r.items) if (prev.id == it.id) { error = where + "duplicate item id"; return false; }
            r.items.push_back(std::move(it));
        } else if (l.compare(0, 7, "detail ") == 0 || l.compare(0, 11, "provenance ") == 0) {
            const bool detail = l[0] == 'd';
            std::string_view rest = l.substr(detail ? 7 : 11);
            const std::size_t sp = rest.find(' ');
            std::uint64_t id = 0;
            if (sp == std::string_view::npos || !number(rest.substr(0, sp), id) || r.items.empty() || r.items.back().id != id) {
                error = where + "detail/provenance must follow its own item"; return false;
            }
            std::string& slot = detail ? r.items.back().detail : r.items.back().provenance;
            if (!slot.empty()) { error = where + "repeated detail/provenance"; return false; }
            slot = std::string(rest.substr(sp + 1));
        } else {
            error = where + "unexpected line"; return false;
        }
    }
    if (r.items.empty() || r.items.size() > kMaxItems) { error = "report has no items or more than 16"; return false; }
    std::uint64_t a = 0, rj = 0, ind = 0;
    for (const auto& it : r.items) (it.state == "Accepted" ? a : it.state == "Rejected" ? rj : ind) += 1;
    if (a != r.accepted || rj != r.rejected || ind != r.indeterminate) { error = "summary counts do not match the items"; return false; }
    out = std::move(r);
    return true;
}

} // namespace nanshe::consignment
