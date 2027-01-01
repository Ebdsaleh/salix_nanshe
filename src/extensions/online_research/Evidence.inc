// Implementation of Evidence.h, included by OnlineResearch.cpp: Core's build names the
// research sources one by one, so this stays inside an existing translation unit.
namespace nanshe::online_research_extension {
namespace {
std::string short_hash(const std::string& s) {
    const auto digest = salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
    return research::hex_digest(digest).substr(0, 16);
}
std::string source_id(const research::Citation& c) { return "s-" + short_hash(c.url + "\n" + c.digest_hex); }
// Web text quoted to a model: no control bytes, no model control sequences.
std::string safe(const std::string& in, std::size_t limit = 4096) {
    return research::utf8_prefix(inert_text(research::sanitize_for_model(research::utf8_prefix(in, limit))), limit);
}
std::string j(const std::string& s) { return json_string(s); }
std::string j_or_null(const std::string& s) { return s.empty() ? "null" : json_string(s); }
std::string list(const std::vector<std::string>& v) {
    std::string out = "[";
    for (std::size_t i = 0; i < v.size(); ++i) out += (i ? "," : "") + j(v[i]);
    return out + "]";
}
std::string joined(const std::vector<std::string>& v, const char* sep) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}

// One retrievable unit. `body` is the only part that may be delivered in slices.
struct Record {
    std::string type, id, fields, text, body;
    bool sliced = false;
};

std::vector<Record> records_of(const Evidence& e, const std::string& request_id) {
    std::vector<Record> out;
    auto source_of = [&](unsigned n) -> const research::Citation* {
        for (const auto& s : e.sources) if (s.number == n) return &s;
        return nullptr;
    };
    auto claim_id = [&](unsigned n, const std::string& text) {
        const auto* s = source_of(n);
        return "c-" + short_hash((s ? s->url + "\n" + s->digest_hex : std::string()) + "\n" + text);
    };
    auto disputed = [&](unsigned n, const std::string& text) {
        for (const auto& c : e.conflicts)
            for (const auto& k : c.claims) if (k.source == n && k.quote == text) return true;
        return false;
    };
    const std::string counts = std::to_string(e.sources.size()) + " sources, " + std::to_string(e.claims.size()) +
                               " claims, " + std::to_string(e.conflicts.size()) + " conflicts, " +
                               std::to_string(e.unknowns.size()) + " unknowns";
    out.push_back({"summary", request_id,
                   ",\"sources\":" + std::to_string(e.sources.size()) + ",\"claims\":" + std::to_string(e.claims.size()) +
                       ",\"conflicts\":" + std::to_string(e.conflicts.size()) + ",\"unknowns\":" + std::to_string(e.unknowns.size()) +
                       ",\"incomplete\":" + list(e.incomplete) +
                       ",\"basis\":\"quotations matched by keyword rules; not fact-checked\"",
                   "SUMMARY " + counts + (e.incomplete.empty() ? "" : "; incomplete: " + joined(e.incomplete, ", ")) +
                       "; not fact-checked",
                   {}});
    for (const auto& c : e.conflicts) {
        std::string sides = "[", text = "CONFLICT " + safe(c.topic, 100) + ":", key = c.topic;
        for (std::size_t i = 0; i < c.claims.size() && i < 6; ++i) {
            const auto& k = c.claims[i];
            const std::string id = claim_id(k.source, k.quote);
            sides += std::string(i ? "," : "") + "{\"value\":" + j(safe(k.value, 40)) + ",\"claim\":" + j(id) +
                     ",\"n\":" + std::to_string(k.source) + "}";
            text += std::string(i ? " /" : "") + " " + safe(k.value, 40) + " [" + std::to_string(k.source) + "]";
            key += "\n" + id;
        }
        out.push_back({"conflict", "k-" + short_hash(key),
                       ",\"status\":\"conflicting\",\"topic\":" + j(safe(c.topic, 100)) + ",\"sides\":" + sides + "]", text, {}});
    }
    for (const auto& u : e.unknowns) {
        const bool skipped = std::find(e.not_checked.begin(), e.not_checked.end(), u) != e.not_checked.end();
        out.push_back({"unknown", "u-" + short_hash(u),
                       std::string(",\"status\":\"") + (skipped ? "not-checked" : "unknown") + "\",\"need\":" + j(safe(u, 120)),
                       (skipped ? "UNKNOWN not searched: " : "UNKNOWN no retrieved source covers: ") + safe(u, 120), {}});
    }
    for (const auto& c : e.claims) {
        const auto* s = source_of(c.source);
        const std::string status = disputed(c.source, c.text) ? "conflicting" : "supported";
        std::vector<std::string> needs;
        for (std::size_t i = 0; i < c.needs.size() && i < 4; ++i) needs.push_back(safe(c.needs[i], 60));
        out.push_back({"claim", claim_id(c.source, c.text),
                       ",\"status\":\"" + status + "\",\"needs\":" + list(needs) + ",\"source\":" +
                           (s ? j(source_id(*s)) : std::string("null")) + ",\"n\":" + std::to_string(c.source) +
                           ",\"text\":" + j(safe(c.text, research::kMaxQuote)),
                       "[" + std::to_string(c.source) + "] " + status + ": " + safe(c.text, research::kMaxQuote), {}});
    }
    for (const auto& s : e.sources) {
        const std::string title = safe(s.title, 120);
        out.push_back({"source", source_id(s),
                       ",\"n\":" + std::to_string(s.number) + ",\"title\":" + j_or_null(title) + ",\"url\":" + j_or_null(s.url) +
                           ",\"retrieved\":" + j_or_null(s.fetched_utc) + ",\"sha256\":" + j_or_null(s.digest_hex) +
                           ",\"injection_warning\":" + (s.injection_warning ? "true" : "false") +
                           ",\"page_truncated\":" + (s.truncated ? "true" : "false") +
                           ",\"excerpt_clipped\":" + (s.excerpt_clipped ? "true" : "false"),
                       "[" + std::to_string(s.number) + "] SOURCE " + (title.empty() ? "(no title)" : title) + "\n" +
                           (s.url.find('<') == std::string::npos ? s.url : std::string("(address withheld)")) +
                           "\nretrieved " + (s.fetched_utc.empty() ? "unknown" : s.fetched_utc) +
                           "\nsha256 " + (s.digest_hex.empty() ? "unknown" : s.digest_hex),
                       safe(s.passage)});
    }
    for (const auto& q : e.queries)
        out.push_back({"query", "q-" + short_hash(q), ",\"text\":" + j(safe(q, 200)), "QUERY " + safe(q, 200), {}});
    for (std::size_t i = 0; i < e.failures.size() && i < 8; ++i)
        out.push_back({"failure", "f-" + short_hash(e.failures[i]), ",\"text\":" + j(safe(e.failures[i], 200)),
                       "FAILED " + safe(e.failures[i], 200), {}});
    return out;
}

// `take` bytes of the body from `offset`; `taken` reports what a UTF-8 boundary allowed.
std::string render(const Record& r, bool text, std::size_t offset, std::size_t take, std::size_t& taken) {
    const std::string part = r.body.empty() ? std::string() : research::utf8_prefix(r.body.substr(offset), take);
    taken = part.size();
    const std::size_t next = offset + part.size();
    const bool more = next < r.body.size();
    if (text) {
        std::string out = r.text + "\n";
        if (!r.body.empty()) out += "excerpt: " + part + (more ? " (continues at offset " + std::to_string(next) + ")" : "") + "\n";
        return out;
    }
    std::string out = "{\"type\":\"" + r.type + "\",\"id\":" + j(r.id) + r.fields;
    if (!r.body.empty())
        out += ",\"excerpt\":" + j(part) + ",\"excerpt_offset\":" + std::to_string(offset) +
               ",\"excerpt_total\":" + std::to_string(r.body.size()) +
               ",\"excerpt_next\":" + (more ? std::to_string(next) : std::string("null"));
    return out + "}";
}
std::vector<Record> coverage_records_of(const Evidence& e, const std::string& request_id) {
    std::vector<Record> out;
    auto numbers = [](const std::vector<unsigned>& v) {
        std::string s = "[";
        for (std::size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + std::to_string(v[i]);
        return s + "]";
    };
    auto id_of = [&](unsigned n) -> std::string {
        for (const auto& s : e.sources) if (s.number == n) return source_id(s);
        return {};
    };
    out.push_back({"coverage_summary", request_id,
                   ",\"parts\":" + std::to_string(e.coverage.size()) + ",\"candidates\":" + std::to_string(e.candidates) +
                       ",\"cited\":" + std::to_string(e.sources.size()) + ",\"duplicates\":" + std::to_string(e.duplicates) +
                       ",\"selection_records\":" + std::to_string(e.selection.size()) +
                       ",\"selection_omitted\":" + std::to_string(e.selection_omitted) +
                       ",\"evidence_bytes\":" + std::to_string(e.evidence_bytes) +
                       ",\"evidence_byte_budget\":" + std::to_string(research::kMaxEvidenceBytes) +
                       ",\"source_budget\":" + std::to_string(research::kMaxInitialSources) +
                       ",\"follow_up_source_budget\":" + std::to_string(research::kMaxFollowUpSources) +
                       ",\"follow_up_reason\":" + j(safe(e.follow_up_reason, 240)) +
                       ",\"form\":" + j_or_null(e.form) + ",\"reads_fetched\":" + std::to_string(e.fetched) +
                       ",\"reads_failed\":" + std::to_string(e.attempted_failed) +
                       ",\"reads_not_attempted\":" + std::to_string(e.not_attempted) +
                       ",\"claims_omitted\":" + std::to_string(e.claims_omitted) +
                       ",\"basis\":\"keyword association; supported-by-source is not verified as true\"",
                   "COVERAGE " + std::to_string(e.coverage.size()) + " parts, " + std::to_string(e.sources.size()) +
                       " of " + std::to_string(e.candidates) + " candidates cited; keyword association, not verification",
                   {}});
    for (const auto& c : e.coverage) {
        std::string ids = "[", subjects;
        for (std::size_t i = 0; i < c.sources.size(); ++i) ids += (i ? "," : "") + j(id_of(c.sources[i]));
        std::vector<std::string> named;
        for (const auto& s : c.subjects) named.push_back(safe(s, 40));
        out.push_back({"coverage", "v-" + short_hash(c.need),
                       ",\"need\":" + j(safe(c.need, 120)) + ",\"before\":" + j(c.before) + ",\"after\":" + j(c.after) + ",\"origin\":" + j(c.origin) +
                           ",\"n\":" + numbers(c.sources) + ",\"sources\":" + ids + "],\"subjects_quoted\":" + list(named),
                       "PART " + safe(c.need, 80) + ": " + c.before + " -> " + c.after + " " + numbers(c.sources), {}});
    }
    for (const auto& s : e.selection) {
        std::vector<std::string> aspects;
        for (std::size_t i = 0; i < s.aspects.size() && i < 6; ++i) aspects.push_back(safe(s.aspects[i], 60));
        const std::string url = s.url.find('<') == std::string::npos ? research::utf8_prefix(inert_text(s.url), 300) : std::string();
        out.push_back({"selection", "s-" + short_hash(s.url),
                       ",\"decision\":\"" + std::string(s.selected ? "selected" : "excluded") + "\",\"reason\":" + j(s.reason) +
                           ",\"url\":" + j_or_null(url) + ",\"title\":" + j_or_null(safe(s.title, 120)) +
                           ",\"n\":" + (s.source ? std::to_string(s.source) : std::string("null")) +
                           ",\"source\":" + j_or_null(s.source ? id_of(s.source) : std::string()) +
                           ",\"pass\":" + std::to_string(s.pass) + ",\"fetch\":" + j(s.fetch) + ",\"query_terms\":" + std::to_string(s.query_terms) +
                           ",\"aspects\":" + list(aspects) + ",\"aspects_basis\":\"" +
                           (s.source ? "cited-passage" : "title-or-snippet-hint") + "\"",
                       std::string(s.selected ? "SELECTED " : "EXCLUDED ") + s.reason + " " + url, {}});
    }
    return out;
}
} // namespace

DetailResult detail_refusal(const std::string& state, const std::string& ref, bool text) {
    if (text) return {false, state, "Research detail: " + state + ". No evidence returned.\n"};
    return {false, state, std::string("{\"contract\":\"") + kDetailContract + "\",\"state\":" + j(state) +
                              ",\"ref\":" + j(research::utf8_prefix(inert_text(ref), 64)) + ",\"complete\":false,\"records\":[]}"};
}

DetailResult render_detail(const Evidence& e, const std::string& ref, const DetailQuery& q,
                           std::uint64_t expires_in_ms, const std::function<bool()>& stop) {
    if (stop && stop()) return detail_refusal("cancelled-retrieval", ref, q.text);
    const std::size_t max = q.max_bytes ? q.max_bytes : (q.text ? kDetailTextMaxBytes : kDetailDefaultBytes);
    if (max < (q.text ? kDetailTextMinBytes : kDetailMinBytes) || max > (q.text ? kDetailTextMaxBytes : kDetailMaxBytes))
        return detail_refusal("invalid-request", ref, q.text);
    std::string key = e.question;
    for (const auto& s : e.sources) key += "\n" + source_id(s);
    const std::string request_id = "rq-" + short_hash(key);
    const auto records = q.coverage ? coverage_records_of(e, request_id) : records_of(e, request_id);

    std::size_t i = q.cursor;
    if (!q.id.empty()) {
        for (i = 0; i < records.size() && records[i].id != q.id; ++i) {}
        if (i == records.size()) return detail_refusal("unknown-id", ref, q.text);
    }
    if (i > records.size() ||
        (q.offset && (i >= records.size() || q.offset >= records[i].body.size() ||
                      (static_cast<unsigned char>(records[i].body[q.offset]) & 0xC0) == 0x80)))
        return detail_refusal("invalid-request", ref, q.text);

    const std::size_t first = i;
    auto envelope = [&](const std::string& body, std::size_t next, std::size_t next_offset, bool done) {
        const std::string page = !done && !q.scope.empty() ? page_token(q.coverage ? q.scope + "\ncoverage" : q.scope, ref, next, next_offset) : std::string();
        if (q.text)
            return "Research detail (untrusted) " + e.state + "; record " + std::to_string(first) + " of " +
                   std::to_string(records.size()) + (done ? "; end" : "; next " + std::to_string(next) +
                   (next_offset ? " offset " + std::to_string(next_offset) : std::string()) +
                   (page.empty() ? std::string() : " page " + page)) + "\n" + body;
        return std::string("{\"contract\":\"") + kDetailContract + "\",\"state\":" + j(e.state) + ",\"ref\":" + j(ref) +
               ",\"request_id\":" + j(request_id) + ",\"expires_in_ms\":" + std::to_string(expires_in_ms) +
               ",\"total_records\":" + std::to_string(records.size()) + ",\"cursor\":" + std::to_string(first) +
               ",\"next_cursor\":" + (done ? std::string("null") : std::to_string(next)) +
               ",\"next_offset\":" + std::to_string(next_offset) + ",\"next_page\":" + j_or_null(page) + ",\"complete\":" + (done ? "true" : "false") +
               ",\"untrusted\":true,\"synthetic\":" + (e.synthetic ? "true" : "false") + ",\"records\":[" + body + "]}";
    };
    // Room for records: the envelope at its widest (not yet done, large next values).
    const std::size_t overhead = envelope({}, 99999, 99999, false).size();
    const std::size_t room = max > overhead ? max - overhead : 0;

    std::string body;
    std::size_t offset = q.offset, next_offset = 0;
    while (i < records.size()) {
        if (stop && stop()) return detail_refusal("cancelled-retrieval", ref, q.text);
        const Record& r = records[i];
        std::size_t taken = 0;
        const std::string whole = render(r, q.text, offset, r.body.size(), taken);
        const std::size_t separator = !q.text && !body.empty() ? 1 : 0;
        if (body.size() + separator + whole.size() <= room) {
            body += (separator ? "," : "") + whole;
            ++i;
            offset = 0;
            if (!q.id.empty()) break;
            continue;
        }
        if (!body.empty()) break;
        // The first record alone is too large: deliver a slice of its excerpt.
        std::size_t lo = 1, hi = r.body.size() > offset ? r.body.size() - offset : 0, best = 0;
        while (lo <= hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (render(r, q.text, offset, mid, taken).size() <= room) { best = mid; lo = mid + 1; }
            else hi = mid - 1;
        }
        std::string piece = best ? render(r, q.text, offset, best, taken) : std::string();
        if (best && taken) {
            body = piece;
            next_offset = offset + taken;
        } else {                           // cannot be shown at this size: say so and move on
            body = q.text ? "OMITTED record " + std::to_string(i) + ": larger than max_bytes\n"
                          : "{\"type\":\"omitted\",\"record\":" + std::to_string(i) + ",\"reason\":\"larger than max_bytes\"}";
            ++i;
        }
        break;
    }
    // A lookup by id is complete once that one record has been delivered whole.
    const bool done = !next_offset && (i >= records.size() || !q.id.empty());
    return {true, e.state, envelope(body, i, next_offset, done)};
}

namespace {
struct Entry {
    std::string ref, scope;
    StoredResult result;
    std::size_t bytes = 0;
    std::chrono::steady_clock::time_point expires;
};
struct Store {
    std::mutex mutex;
    std::deque<Entry> live;                                  // oldest first
    std::deque<std::pair<std::string, std::string>> gone;    // ref, scope
    std::uint32_t ttl_ms = kDefaultEvidenceTtlMs;
    std::uint32_t next = 0;
    std::size_t bytes = 0;
    std::deque<Entry>::iterator retire(std::deque<Entry>::iterator it) {
        if (gone.size() >= 64) gone.pop_front();
        gone.emplace_back(it->ref, it->scope);
        bytes -= it->bytes;
        return live.erase(it);
    }
    void sweep() {
        const auto now = std::chrono::steady_clock::now();
        for (auto it = live.begin(); it != live.end();)
            if (now >= it->expires) it = retire(it);
            else ++it;
    }
    std::size_t held(const std::string& scope) const {
        std::size_t n = 0;
        for (const auto& e : live) n += e.scope == scope;
        return n;
    }
    // Over a process limit, the scope holding the most gives up its oldest, so one busy
    // caller cannot push out a quiet one's only result.
    void make_room(const std::string& scope, std::size_t incoming) {
        while (held(scope) >= kEvidenceCapacity)
            for (auto it = live.begin(); it != live.end(); ++it)
                if (it->scope == scope) { retire(it); break; }
        while (!live.empty() && (live.size() >= kEvidenceTotal || bytes + incoming > kEvidenceTotalBytes)) {
            auto victim = live.begin();
            std::size_t most = 0;
            for (auto it = live.begin(); it != live.end(); ++it) {
                const std::size_t n = held(it->scope);
                if (n > most) { most = n; victim = it; }
            }
            retire(victim);
        }
    }
};
Store& store() { static Store s; return s; }
// Seven decimal digits (Core accepts at most that), counting up from a random start: never
// reused within a process, and unlikely to name anything after a restart. It is a handle,
// not a secret: access is limited by the caller's scope.
std::string new_ref(Store& s) {
    if (!s.next) s.next = 1000000 + std::random_device{}() % 8000000;
    return std::to_string(++s.next);
}
const std::string& page_key() {
    static const std::string key = [] {
        std::random_device random;
        std::string out;
        for (int i = 0; i < 8; ++i) out += std::to_string(random()) + ".";
        return out;
    }();
    return key;
}
std::size_t weight(const StoredResult& r) {
    std::size_t n = r.json.size();
    if (!r.evidence) return n;
    const Evidence& e = *r.evidence;
    n += e.question.size();
    for (const auto* list : {&e.incomplete, &e.queries, &e.unknowns, &e.failures})
        for (const auto& s : *list) n += s.size();
    for (const auto& s : e.sources) n += s.title.size() + s.url.size() + s.passage.size() + 128;
    for (const auto& c : e.claims) n += c.text.size() + 64;
    for (const auto& c : e.conflicts)
        for (const auto& k : c.claims) n += k.quote.size() + k.value.size() + 32;
    return n;
}
} // namespace

std::string page_token(const std::string& scope, const std::string& ref, std::size_t cursor, std::size_t offset) {
    const std::string at = std::to_string(cursor) + "." + std::to_string(offset);
    return "p1." + at + "." + short_hash(page_key() + std::to_string(scope.size()) + ":" + scope + ref + "." + at);
}
bool open_page_token(const std::string& token, const std::string& scope, const std::string& ref,
                     std::size_t& cursor, std::size_t& offset) {
    const auto a = token.find('.'), b = a == std::string::npos ? a : token.find('.', a + 1);
    const auto c = b == std::string::npos ? b : token.find('.', b + 1);
    if (c == std::string::npos) return false;
    const std::string first = token.substr(a + 1, b - a - 1), second = token.substr(b + 1, c - b - 1);
    for (const auto* n : {&first, &second})
        if (n->empty() || n->size() > 7 || n->find_first_not_of("0123456789") != std::string::npos) return false;
    const std::size_t at_cursor = std::stoul(first), at_offset = std::stoul(second);
    if (page_token(scope, ref, at_cursor, at_offset) != token) return false;
    cursor = at_cursor;
    offset = at_offset;
    return true;
}

void set_evidence_ttl_ms(std::uint32_t ttl_ms) {
    auto& s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.ttl_ms = std::max<std::uint32_t>(1, std::min(ttl_ms, kMaxEvidenceTtlMs));
}

std::string keep_evidence(const std::string& scope, StoredResult result) {
    auto& s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.sweep();
    const std::size_t bytes = weight(result);
    const std::string ref = new_ref(s);
    if (bytes > kEvidenceEntryBytes) return ref;      // too large to keep: unknown on retrieval
    s.make_room(scope, bytes);
    s.bytes += bytes;
    s.live.push_back({ref, scope, std::move(result), bytes,
                      std::chrono::steady_clock::now() + std::chrono::milliseconds(s.ttl_ms)});
    return ref;
}

std::string unused_ref() {
    auto& s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    return new_ref(s);
}

void drop_evidence(const std::string& owner) {
    auto& s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    for (auto it = s.live.begin(); it != s.live.end();)
        if (it->result.owner == owner) it = s.retire(it);
        else ++it;
}

Lookup find_evidence(const std::string& scope, const std::string& ref, StoredResult& out) {
    auto& s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.sweep();
    for (const auto& e : s.live)
        if (e.ref == ref && e.scope == scope) {
            out = e.result;
            out.expires_in_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                e.expires - std::chrono::steady_clock::now()).count());
            return Lookup::Found;
        }
    // Another scope's reference looks exactly like one that never existed.
    for (const auto& g : s.gone) if (g.first == ref && g.second == scope) return Lookup::Expired;
    return Lookup::Unknown;
}
} // namespace nanshe::online_research_extension
