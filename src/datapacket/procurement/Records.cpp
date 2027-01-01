#include "Records.h"
#include <datapacket/Sha256.h>
#include <algorithm>
#include <limits>
#include <string_view>
#include <tuple>
#include <type_traits>

namespace ap1 {
D hash(const Bytes& b) { return salix::datapacket::sha256(b); }
D hash(const std::string& s) {
    return salix::datapacket::sha256(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
}

namespace {
auto fields(const Binding& b) noexcept {
    return std::tie(b.epoch, b.conversation, b.previousJournalPin, b.message, b.request,
                    b.correlation, b.order, b.questionBytes, b.questionHash, b.profileHash);
}
void need(bool ok, const char* reason) {
    if (!ok) throw Error(reason);
}
template<class T> bool nonzero(const T& value) { return value != T{}; }
template<std::size_t N> bool among(const std::string& s, const std::string_view (&values)[N]) {
    return std::find(std::begin(values), std::end(values), s) != std::end(values);
}
void reason(const std::string& s) {
    static constexpr std::string_view words[] = {
        "OK", "NOT_ATTEMPTED", "POLICY", "UNAUTHORIZED", "STALE", "OFFLINE", "DNS", "TLS",
        "REDIRECT", "HTTP404", "HTTP_OTHER", "TIMEOUT", "IO", "SIZE", "UNSUPPORTED", "MIME",
        "UTF8", "CONTROL", "HASH", "BINDING", "REPLAY", "SEQUENCE", "MALWARE", "SCAN_UNAVAILABLE",
        "SCAN_ERROR", "PARSER", "SET_INCOMPLETE", "BUDGET", "TEMPLATE", "EVALUATION", "CANCEL",
        "DISCONNECT", "JOURNAL", "UNKNOWN"
    };
    need(among(s, words), "UNSUPPORTED");
}

// S(n) is stricter than UTF-8 cargo. Even line breaks are illegal metadata.
void metadata(const std::string& s) {
    for (std::size_t i = 0; i < s.size();) {
        auto first = static_cast<unsigned char>(s[i++]);
        need(first < 0x80 || (first >= 0xc2 && first <= 0xf4), "UTF8");
        unsigned rest = first < 0x80 ? 0u : first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
        unsigned cp = first & (rest ? (0x3fu >> rest) : 0x7fu);
        need(rest <= s.size() - i, "UTF8");
        for (unsigned j = 0; j < rest; ++j) {
            auto c = static_cast<unsigned char>(s[i++]);
            need((c & 0xc0u) == 0x80u, "UTF8");
            cp = (cp << 6) | (c & 0x3fu);
        }
        need(!(rest == 2 && cp < 0x800) && !(rest == 3 && cp < 0x10000) &&
             !(cp >= 0xd800 && cp <= 0xdfff) && cp <= 0x10ffff, "UTF8");
        need(cp >= 32 && !(cp >= 127 && cp <= 159) && cp != 0x061c && cp != 0x200e && cp != 0x200f &&
             !(cp >= 0x2028 && cp <= 0x202e) && !(cp >= 0x2066 && cp <= 0x2069) && cp != 0xfeff, "CONTROL");
    }
}

// Share wire field order between the checked reader and writer. The count is
// validated before resizing, including for optional fields and segment data.
struct Writer {
    Bytes bytes;
    void tag(std::string_view magic) {
        bytes.insert(bytes.end(), magic.begin(), magic.end());
    }
    template<class T> void value(T n) {
        static_assert(std::is_unsigned_v<T>);
        auto v = static_cast<std::uint64_t>(n);
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            bytes.push_back(static_cast<std::uint8_t>(v));
            v >>= 8;
        }
    }
    template<std::size_t N> void value(const std::array<std::uint8_t,N>& a) {
        bytes.insert(bytes.end(), a.begin(), a.end());
    }
    template<class T> void option(const std::optional<T>& v) {
        value(static_cast<std::uint8_t>(v.has_value()));
        if (v) {
            if constexpr (!std::is_integral_v<T>) need(nonzero(*v), "BINDING");
            value(*v);
        }
    }
    void str(const std::string& s, std::uint16_t max) {
        need(s.size() <= max, "SIZE");
        metadata(s);
        value(static_cast<std::uint16_t>(s.size()));
        tag(s);
    }
    template<class T> void count(const std::vector<T>& v) {
        need(!v.empty() && v.size() <= 8, "SIZE");
        value(static_cast<std::uint8_t>(v.size()));
    }
    void payload(const Bytes& b) {
        need(!b.empty() && b.size() <= 16384, "SIZE");
        value(static_cast<std::uint32_t>(b.size()));
        value(hash(b));
        bytes.insert(bytes.end(), b.begin(), b.end());
    }
};
struct Reader {
    const Bytes& bytes;
    std::size_t pos = 0;
    const std::uint8_t* take(std::size_t n) {
        need(n <= bytes.size() - pos, "SIZE");
        pos += n;
        return bytes.data() + (pos - n);
    }
    void tag(std::string_view magic) {
        need(std::equal(magic.begin(), magic.end(), take(magic.size())), "UNSUPPORTED");
    }
    template<class T> void value(T& n) {
        static_assert(std::is_unsigned_v<T>);
        const auto* data = take(sizeof(T));
        std::uint64_t v = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i)
            v |= std::uint64_t(data[i]) << (i * 8);
        n = static_cast<T>(v);
    }
    template<std::size_t N> void value(std::array<std::uint8_t,N>& a) {
        std::copy_n(take(N), N, a.begin());
    }
    std::uint8_t byte() { return *take(1); }
    template<class T> void option(std::optional<T>& v) {
        auto present = byte();
        need(present <= 1, "PARSER");
        if (present) value(v.emplace());
        else v.reset();
    }
    void str(std::string& s, std::uint16_t max) {
        std::uint16_t n;
        value(n);
        need(n <= max, "SIZE");
        s.assign(reinterpret_cast<const char*>(take(n)), n);
        metadata(s);
    }
    template<class T> void count(std::vector<T>& v) {
        auto n = byte();
        need(n && n <= 8 && n <= (bytes.size() - pos) / 16, "SIZE");
        v.resize(n);
    }
    void payload(Bytes& b) {
        std::uint32_t n;
        value(n);
        need(n && n <= 16384, "SIZE");
        D digest;
        value(digest);
        const auto* p = take(n);
        need(salix::datapacket::sha256(p, n) == digest, "HASH");
        b.assign(p, p + n);
    }
};
template<class IO> void version(IO& io) {
    std::uint16_t v = 1;
    io.value(v);
    need(v == 1, "UNSUPPORTED");
}
template<class IO> void absent(IO& io) {
    std::uint8_t present = 0;
    io.value(present);
    need(!present, "POLICY");
}
template<class IO, class T> void binding(IO& io, T& b) {
    io.value(b.epoch); io.value(b.conversation); io.value(b.previousJournalPin);
    io.value(b.message); io.value(b.request); io.value(b.correlation); io.value(b.order);
    io.value(b.questionBytes); io.value(b.questionHash); io.value(b.profileHash);
    need(nonzero(b.epoch) && nonzero(b.conversation) && nonzero(b.previousJournalPin) &&
         nonzero(b.message) && b.request == 2 && b.correlation && nonzero(b.order) &&
         nonzero(b.questionHash) && nonzero(b.profileHash), "BINDING");
    need(b.questionBytes && b.questionBytes <= 4082, "SIZE");
}
template<class IO, class T> void start(IO& io, T& r, const char* magic, bool versioned = false) {
    io.tag(magic);
    if (versioned) version(io);
    binding(io, r.binding);
    io.value(r.manifest);
    need(nonzero(r.manifest), "BINDING");
}
template<class IO, class T> void caps(IO& io, T& c) {
    io.tag("APC1"); version(io);
    io.value(c.clientNonce); io.value(c.count); io.value(c.file); io.value(c.total);
    io.value(c.chunk); io.value(c.mode); io.value(c.ttlMs);
    need(nonzero(c.clientNonce), "BINDING");
    need(c.mode == 1 || c.mode == 2, "POLICY");
    need(c.count && c.count <= 8 && c.file && c.file <= 262144 && c.total && c.total <= 1048576 &&
         c.chunk >= 4096 && c.chunk <= 16384 && c.ttlMs && c.ttlMs <= 30000, "SIZE");
}
template<class IO, class T> void selection(IO& io, T& s) {
    caps(io, s.caps);
    io.value(s.epoch); io.value(s.offerHash); io.value(s.policyDigest);
    need(nonzero(s.epoch) && nonzero(s.offerHash) && nonzero(s.policyDigest), "BINDING");
}
template<class V, class T> void uniqueId(const V& all, const T& current) {
    need(nonzero(current.id), "BINDING");
    for (const auto& v : all) {
        if (&v == &current) break;
        need(v.id != current.id, "REPLAY");
    }
}
template<class IO, class T> void order(IO& io, T& o) {
    io.tag("APM1"); version(io); binding(io, o.binding);
    io.str(o.destination,64); io.str(o.policy,64); io.value(o.policyVersion);
    io.value(o.grant); io.value(o.permission); io.value(o.ttlMs);
    absent(io); // legacyDpm
    need(o.destination == "resident-context" &&
         (o.policy == "local-dev-text-v1" || o.policy == scanPolicy) &&
         o.policyVersion == 1 && !o.permission && nonzero(o.grant), "POLICY");
    need(o.ttlMs && o.ttlMs <= 30000, "SIZE");
    io.count(o.items);
    std::uint32_t total = 0;
    for (auto& item : o.items) {
        io.value(item.id); uniqueId(o.items, item);
        io.value(item.origin); io.value(item.method);
        need(!item.origin && !item.method, "POLICY");
        io.str(item.source,128); io.str(item.display,255); io.str(item.expectedMime,96);
        io.str(item.format,24); io.str(item.purpose,64);
        io.option(item.declaredSize); io.option(item.expectedHash); io.value(item.maxBytes);
        absent(io); absent(io); // parent, Web
        need(!item.source.empty() && std::all_of(item.source.begin(), item.source.end(),
             [](unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                 (c >= 'A' && c <= 'Z') || c == '-' || c == '_'; }), "POLICY");
        for (const auto& prior : o.items) {
            if (&prior == &item) break;
            need(prior.source != item.source, "REPLAY");
        }
        need(!item.display.empty() && item.display.find_first_of("/\\:*?\"<>|") == std::string::npos &&
             item.display.back() != '.' && item.display.back() != ' ', "CONTROL");
        need(item.expectedMime == "text/plain" && item.purpose == "answer-question", "MIME");
        static constexpr std::string_view formats[] = {"txt","md","markdown","c","cc","cpp","cxx","h",
            "hh","hpp","hxx","py","json","yaml","yml","cmake","ini","toml","csv","tsv"};
        need(among(item.format, formats), "UNSUPPORTED");
        need(item.maxBytes && item.maxBytes <= 262144 && item.maxBytes <= 1048576 - total &&
             item.declaredSize == item.maxBytes, "SIZE");
        need(item.expectedHash && nonzero(*item.expectedHash), "HASH");
        total += item.maxBytes;
    }
}
template<class IO, class T> void event(IO& io, T& r) {
    start(io,r,"JEV1");
    io.value(r.actor); io.value(r.seq); io.value(r.prev); io.value(r.elapsedMs);
    io.option(r.item); io.value(r.attempt);
    io.str(r.event,32); io.str(r.reason,48);
    io.option(r.observedBytes); io.option(r.digest); io.option(r.detail);
    static constexpr std::string_view names[] = {
        "Freeze","Consent","Attempt","Obtained","Verified","Quarantined","ScanStart","Scan","Decision",
        "Resolve","Connect","Redirect","Response","Retry","Offer","Segment","EndSet",
        "Received","Admitted","Transported","Plan","Evaluate","Included","Output","Ack",
        "Commit","NoCommit","Terminal","Purge","Error","Refused","Cancelled","Timeout",
        "Disconnect","Unknown"
    };
    need(among(r.event,names) && r.actor <= 1,"UNSUPPORTED");
    reason(r.reason);
    need(r.seq && r.seq <= 2048 && (r.seq == 1) == !nonzero(r.prev),"SEQUENCE");
    if (r.event == "ScanStart")
        need(r.item && r.attempt == 1 && r.observedBytes && *r.observedBytes &&
             *r.observedBytes <= 262144 && r.digest && r.detail && r.reason == "OK", "BINDING");
}

bool scannerLabel(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '_' || c == '-' || c == '+';
    });
}

// ACR1 records observations only. A valid encoding cannot substitute for
// verifying the provider, current challenge and exact local snapshot.
void scannedRow(const Row& row, std::uint8_t phase) {
    const bool clean = row.verdict == 1;
    const bool included = row.outcome == 1;
    if (row.verdict == 1 || row.verdict == 2 || row.verdict == 5) {
        // Clean, detected and suspicious are observations from a running engine.
        const auto split = row.scannerVersion.find('+');
        need(scannerLabel(row.scanner) && scannerLabel(row.scannerVersion) &&
             split != std::string::npos && split && split + 1 < row.scannerVersion.size() &&
             row.scanner_executed == 1 && row.malware_clearance == static_cast<std::uint8_t>(clean) &&
             row.acquired == 1 && row.quarantine == 1, "POLICY");
    } else {
        need(!row.scanner_executed && !row.malware_clearance &&
             row.scanner.empty() && row.scannerVersion.empty(), "POLICY");
    }
    if (phase < 4) {
        need(!row.outcome && row.reason == "OK" && row.acquired == 1 &&
             row.transport == (phase == 3 ? 2 : 0), "POLICY");
        if (phase == 1)
            need(!row.verdict && !row.decision && row.quarantine <= 1, "POLICY");
        else
            need(clean, "POLICY"); // Offer, Decision and Transport require admission.
    } else {
        need(row.outcome && (included == (row.reason == "OK")), "SET_INCOMPLETE");
    }
    need(!row.representation || included, "EVALUATION");
    if (clean) {
        need(row.decision == 2, "POLICY");
        return; // Later failure does not erase a genuinely clean scan.
    }
    need(!row.transport && !included, "POLICY");
    switch (row.verdict) {
    case 0: // No attempt or a failure before the scanner.
        need(row.decision == 0 || row.decision == 3 || row.decision == 4, "POLICY");
        break;
    case 2:
        need(row.decision == 3 && row.outcome == 3 && row.reason == "MALWARE", "POLICY");
        break;
    case 3:
        need(row.decision == 4 && row.outcome == 4 && row.reason == "SCAN_UNAVAILABLE", "POLICY");
        break;
    case 4:
        need(row.decision == 4 &&
             ((row.outcome == 4 && (row.reason == "SCAN_ERROR" || row.reason == "TIMEOUT")) ||
              ((row.outcome == 4 || row.outcome == 6) && row.reason == "CANCEL")), "POLICY");
        break;
    case 5:
        need(row.decision == 4 && row.outcome == 4 && row.reason == "SCAN_ERROR", "POLICY");
        break;
    default:
        throw Error("UNSUPPORTED");
    }
}

template<class IO, class T> void report(IO& io, T& r) {
    start(io,r,"ACR1",true);
    io.value(r.revision); io.option(r.prior); io.value(r.issuer); io.value(r.phase);
    io.value(r.eventHead); absent(io); // legacyDpr
    need(r.issuer <= 1 && r.phase <= 5 && nonzero(r.eventHead),"BINDING");
    need(r.revision && r.revision <= 2048 && (r.revision == 1) == !r.prior, "SEQUENCE");
    if (r.phase != 5)
        need(r.phase ? (r.revision > 1 && r.issuer == 1) : (r.revision == 1 && !r.issuer),"SEQUENCE");
    io.count(r.rows);
    for (auto& row : r.rows) {
        io.value(row.id); uniqueId(r.rows, row);
        io.value(row.attempts); io.value(row.acquired); absent(io);
        need(!row.finalLocator, "POLICY");
        io.str(row.observedMime,96); io.option(row.bytes); io.option(row.hash);
        io.value(row.quarantine); io.str(row.scanner,64); io.str(row.scannerVersion,64);
        io.value(row.verdict); io.value(row.scanner_executed); io.value(row.malware_clearance);
        io.str(row.policy,64); io.value(row.decision); io.value(row.transport);
        io.option(row.representation); io.value(row.includedBytes);
        io.value(row.outcome); io.str(row.reason,48);
        reason(row.reason);
        need(row.acquired <= 3 && row.quarantine <= 2 && row.decision <= 4 &&
             row.transport <= 2 && row.outcome <= 8,"UNSUPPORTED");
        need(row.policy == r.rows.front().policy && row.attempts <= 1, "POLICY");
        const bool scanned = row.policy == scanPolicy;
        if (scanned) {
            scannedRow(row, r.phase);
            need((row.outcome == 1) == (r.rows.front().outcome == 1), "SET_INCOMPLETE");
        } else {
            need(!row.verdict && !row.scanner_executed && !row.malware_clearance &&
                 row.scanner.empty() && row.scannerVersion.empty() && row.decision != 2 &&
                 row.policy == "local-dev-text-v1", "POLICY");
        }
        need(row.observedMime.empty() || row.observedMime == "text/plain","MIME");
        need(!row.bytes || *row.bytes <= 262144, "SIZE");
        if (row.acquired == 1)
            need(row.attempts == 1 && row.bytes && *row.bytes && row.hash &&
                 row.observedMime == "text/plain", "SET_INCOMPLETE");
        if (!r.phase)
            need(row.acquired == 1 && row.quarantine == 1 && row.decision == (scanned ? 2 : 1) &&
                 !row.transport && !row.outcome && row.reason == "OK" && !row.representation,"POLICY");
        if (r.phase == 5) need(row.outcome != 0, "SET_INCOMPLETE");
        if (row.outcome == 1)
            need(r.phase >= 4 && row.acquired == 1 && row.decision == (scanned ? 2 : 1) && row.transport == 2 &&
                 row.reason == "OK" && row.representation == row.hash && row.bytes == row.includedBytes,
                 "EVALUATION");
        else need(!row.includedBytes,"EVALUATION");
    }
}
template<class IO, class T> void receipt(IO& io, T& r) {
    start(io,r,"ARR1"); io.value(r.offer); io.value(r.report);
    io.value(r.phase); io.value(r.eventHead); io.value(r.receiptSeq); io.value(r.previous);
    need(nonzero(r.offer) && nonzero(r.report) && nonzero(r.eventHead), "BINDING");
    need(r.phase <= 6 && r.receiptSeq && r.receiptSeq <= 5 &&
         (r.receiptSeq == 1) == !nonzero(r.previous) &&
         (r.phase >= 5 || r.receiptSeq == r.phase + 1u),"SEQUENCE");
    io.count(r.rows);
    for (auto& row : r.rows) {
        io.value(row.id); uniqueId(r.rows,row);
        io.value(row.bytes); io.option(row.hash); io.str(row.status,32);
        io.value(row.coverageStart); io.value(row.coverageEnd);
        static constexpr std::string_view statuses[] = {
            "Pending","Included","Missing","Rejected","Held","Failed","Cancelled","Excluded","Unknown"
        };
        need(among(row.status,statuses),"UNSUPPORTED");
        need(row.bytes <= 262144 && (r.phase > 4 || (row.bytes && row.hash)), "SIZE");
        need((r.phase == 4) == (row.status == "Included") && (r.phase < 4) == (row.status == "Pending") &&
             !row.coverageStart && row.coverageEnd == (r.phase == 4 ? row.bytes : 0u), "EVALUATION");
    }
    std::uint8_t present = r.proof ? 1 : 0;
    io.value(present);
    need(present <= 1 && (present != 0) == (r.phase == 4),"EVALUATION");
    if (present) {
        if constexpr (std::is_same_v<IO,Reader>) r.proof.emplace();
        auto& p = *r.proof;
        io.value(p.call); io.value(p.modelDigest); io.value(p.stageDigest);
        io.value(p.formattedTokens); io.value(p.evaluatedTokens); io.value(p.effectiveOutput);
        io.value(p.backend); io.value(p.coverageMapDigest);
        need(nonzero(p.call) && nonzero(p.modelDigest) && nonzero(p.stageDigest) &&
             nonzero(p.coverageMapDigest) && p.formattedTokens && p.formattedTokens == p.evaluatedTokens &&
             p.effectiveOutput && p.effectiveOutput <= 8192 && p.backend <= 1, "EVALUATION");
    }
}
template<class IO, class T> void segment(IO& io, T& r) {
    start(io,r,"ASG1");
    io.value(r.offer); io.value(r.id); io.value(r.index); io.value(r.offset); io.payload(r.chunk);
    need(nonzero(r.offer) && nonzero(r.id), "BINDING");
    need(r.index < 264 && r.offset < 262144 && r.chunk.size() <= 262144 - r.offset, "SIZE");
}
template<class IO, class T> void endSet(IO& io, T& r) {
    start(io,r,"AEN1");
    io.value(r.offer); io.value(r.segmentCount); io.value(r.totalBytes);
    need(nonzero(r.offer),"BINDING");
    need(r.segmentCount && r.segmentCount <= 264 && r.totalBytes && r.totalBytes <= 1048576, "SIZE");
}
template<class IO, class T> void abortSet(IO& io, T& r) {
    start(io,r,"AAB1"); io.str(r.reason,48); reason(r.reason);
    need(r.reason != "OK","UNSUPPORTED");
}
} // namespace

bool operator==(const Binding& a, const Binding& b) noexcept { return fields(a) == fields(b); }

// No partial record escapes. Re-encoding checks canonical form including
// sentinel handling on optional identifiers and digest fields.
#define AP1_CODEC(Type, visit, maximum)                                                \
Bytes encode(const Type& record) {                                                   \
    Writer w; visit(w, record);                                                      \
    need(w.bytes.size() <= (maximum), "SIZE");                                        \
    return std::move(w.bytes);                                                       \
}                                                                                    \
Type decode##Type(const Bytes& bytes) {                                              \
    need(!bytes.empty() && bytes.size() <= (maximum), "SIZE");                        \
    Reader reader{bytes}; Type record{}; visit(reader, record);                       \
    need(reader.pos == bytes.size() && encode(record) == bytes, "PARSER");            \
    return record;                                                                   \
}
AP1_CODEC(Binding, binding, 196)
AP1_CODEC(Caps, caps, 40)
AP1_CODEC(Selection, selection, 120)
AP1_CODEC(Order, order, 16384)
AP1_CODEC(Event, event, 16384)
AP1_CODEC(Report, report, 16384)
AP1_CODEC(Receipt, receipt, 16384)
AP1_CODEC(Segment, segment, 32768 - 88)
AP1_CODEC(EndSet, endSet, 16384)
AP1_CODEC(Abort, abortSet, 16384)
#undef AP1_CODEC
} // namespace ap1
