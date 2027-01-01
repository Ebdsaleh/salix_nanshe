#include "ScanAdmission.h"
#include <algorithm>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/rand.h>
#endif

namespace ap1 {
namespace {
using namespace std::chrono;
void requireScan(bool value) {
    if (!value) throw Error("SCAN_ERROR");
}
std::uint64_t utc() {
    auto n = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    requireScan(n > 0);
    return static_cast<std::uint64_t>(n);
}
U freshChallenge() {
    U u{};
#ifdef _WIN32
    requireScan(BCryptGenRandom(nullptr, u.data(), static_cast<ULONG>(u.size()),
                                 BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
#else
    requireScan(RAND_bytes(u.data(), static_cast<int>(u.size())) == 1);
#endif
    requireScan(u != U{});
    return u;
}
template<class T> void append(Bytes& out, const T& b) {
    out.insert(out.end(), b.begin(), b.end());
}
void number(Bytes& out, std::uint64_t x) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>(x & 255));
        x >>= 8;
    }
}
void label(Bytes& out, const std::string& text) {
    requireScan(!text.empty() && text.size() <= 64 &&
                text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
                    == std::string::npos);
    out.push_back(static_cast<std::uint8_t>(text.size()));
    append(out, text);
}
void checkTime(const Policy& p, Deadline deadline) {
    if (steady_clock::now() >= deadline) throw Error("TIMEOUT");
    p.poll();
}
ScanClaim waitForClaim(const ScanTrust& trust, const ScanRequest& req, const Bytes& bytes,
                       const Policy& p, Deadline limit) {
    if (!trust.begin || trust.key == ScanPublicKey{} || trust.provider.empty())
        throw Error("SCAN_UNAVAILABLE");
    // An adapter gets its own immutable copy. Retaining it cannot change
    // the snapshot subsequently used for transport or context construction.
    auto job = trust.begin(req, std::make_shared<const Bytes>(bytes), limit);
    if (!job) throw Error("SCAN_UNAVAILABLE");
    for (;;) {
        checkTime(p, limit);
        auto result = job->poll();
        checkTime(p, limit);
        if (result) return std::move(*result);
        std::this_thread::sleep_for(milliseconds(2));
    }
}
void adjudicate(const ScanClaim& c, Row& row) {
    switch (c.verdict) {
    case ScanVerdict::Timeout: throw Error("TIMEOUT");
    case ScanVerdict::Cancelled: throw Error("CANCEL");
    case ScanVerdict::Unavailable: throw Error("SCAN_UNAVAILABLE");
    case ScanVerdict::Error: throw Error("SCAN_ERROR");
    case ScanVerdict::Clean:
    case ScanVerdict::Malicious:
    case ScanVerdict::Suspicious: break;
    default: throw Error("SCAN_ERROR");
    }
    row.scanner = c.provider;
    row.scannerVersion = c.engine + "+" + c.signatures;
    row.verdict = static_cast<std::uint8_t>(c.verdict);
    row.scanner_executed = 1;
    if (c.verdict == ScanVerdict::Malicious) throw Error("MALWARE");
    if (c.verdict == ScanVerdict::Suspicious) throw Error("SCAN_ERROR");
    row.malware_clearance = 1;
    row.decision = 2;
}
} // namespace

Bytes scanRequestBytes(const ScanRequest& q) {
    Bytes b{'S','Q','R','1',q.actor};
    append(b, q.manifest);
    append(b, q.item);
    append(b, q.target);
    append(b, q.challenge);
    number(b, q.bytes);
    number(b, q.issued);
    return b;
}
Bytes scanSigningBytes(const ScanClaim& c) {
    Bytes b{'S','V','E','1',static_cast<std::uint8_t>(c.verdict)};
    append(b, c.requestHash);
    append(b, c.target);
    number(b, c.bytes);
    number(b, c.started);
    number(b, c.completed);
    number(b, c.definitions);
    label(b, c.provider);
    label(b, c.engine);
    label(b, c.signatures);
    requireScan(c.engine.size() + c.signatures.size() < 64);
    return b;
}

ScanBatch::ScanBatch(const Order& o, std::uint8_t actor, Journal& journal)
    : manifest_(hash(encode(o))), actor_(actor), journal_(journal) {
    if (actor > 1 || o.policy != scanPolicy) throw Error("POLICY");
    if (!journal.matches(o.binding, manifest_, actor)) throw Error("BINDING");
}

void ScanBatch::inspect(const Order& o, std::size_t i, const Bytes& bytes, const Policy& p) {
    if (closed_) throw Error("REPLAY");
    closed_ = true; // Poison the attempt until durable success.
    if (i != results_.size() || i >= o.items.size()) throw Error("REPLAY");
    if (!p.requiredScan || hash(encode(o)) != manifest_) throw Error("POLICY");
    const auto& item = o.items[i];
    if (bytes.size() != item.maxBytes || hash(bytes) != *item.expectedHash) throw Error("HASH");
    if (!i) limit_ = steady_clock::now() + seconds(3);
    const ScanRequest q{manifest_, *item.expectedHash, item.id, freshChallenge(), bytes.size(), utc(), actor_};
    const auto request = scanRequestBytes(q);
    const D challenge = hash(request);
    journal_.add("ScanStart", "OK", item.id, q.bytes, q.target, challenge);

    Bytes evidence{'S','E','V','1'};
    append(evidence, request);
    Row row;
    row.id = item.id;
    row.policy = scanPolicy;
    std::string reason = "SCAN_ERROR";
    try {
        checkTime(p, limit_);
        const auto trust = installedScanTrust();
        const auto claim = waitForClaim(trust, q, bytes, p, limit_);
        const auto transcript = scanSigningBytes(claim);
        const auto now = utc();
        requireScan(claim.provider == trust.provider && claim.requestHash == challenge &&
                    claim.target == q.target && claim.bytes == q.bytes &&
                    q.issued <= claim.started && claim.started <= claim.completed &&
                    claim.completed <= now && now - q.issued <= 3000 &&
                    claim.definitions && claim.definitions <= claim.started &&
                    now - claim.definitions <= 86400000 &&
                    verifyScanSignature(trust.key, transcript, claim.signature));
        append(evidence, hash(Bytes(trust.key.begin(), trust.key.end())));
        append(evidence, transcript);
        append(evidence, claim.signature);
        checkTime(p, limit_);
        if (bytes.size() != q.bytes || hash(bytes) != q.target) throw Error("HASH");
        adjudicate(claim, row);
        reason = "OK";
    } catch (const Error& e) {
        if (e.reason == "TIMEOUT" || e.reason == "CANCEL" || e.reason == "SCAN_UNAVAILABLE" ||
            e.reason == "HASH") reason = e.reason;
        if (row.verdict == 2) reason = "MALWARE";
    } catch (...) {
        // Adapter exceptions and diagnostics never cross into status strings.
    }
    if (reason != "OK") {
        if (!row.verdict) row.verdict = static_cast<std::uint8_t>(reason == "SCAN_UNAVAILABLE" ? 3 : 4);
        row.decision = static_cast<std::uint8_t>(row.verdict == 2 ? 3 : 4);
        row.outcome = static_cast<std::uint8_t>(reason == "CANCEL" ? 6 : row.decision);
        row.reason = reason == "HASH" ? "SCAN_ERROR" : reason;
    }
    number(evidence, utc());
    label(evidence, reason);
    const D detail = journal_.recordScan(item.id, evidence);
    journal_.add("Scan", reason, item.id, q.bytes, q.target, detail);
    journal_.add("Decision", reason, item.id, q.bytes, q.target, detail);
    results_.push_back(std::move(row));
    if (reason != "OK") throw Error(reason);
    closed_ = false;
}

void ScanBatch::consume(const Order& o, const Snapshots& files, std::uint8_t actor) {
    if (closed_) throw Error("REPLAY");
    closed_ = true;
    if (actor != actor_ || hash(encode(o)) != manifest_ || files.size() != o.items.size() ||
        results_.size() != files.size()) throw Error("BINDING");
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& item = o.items[i];
        if (!results_[i].malware_clearance || files[i].size() != item.maxBytes ||
            hash(files[i]) != *item.expectedHash) throw Error("HASH");
    }
    if (steady_clock::now() >= limit_) throw Error("TIMEOUT");
}

void ScanBatch::project(std::vector<Row>& rows) const {
    if (rows.size() < results_.size()) throw Error("BINDING");
    for (std::size_t i = 0; i < results_.size(); ++i) {
        auto& row = rows[i];
        const auto& s = results_[i];
        if (row.id != s.id) throw Error("BINDING");
        row.policy = scanPolicy;
        row.scanner = s.scanner;
        row.scannerVersion = s.scannerVersion;
        row.verdict = s.verdict;
        row.scanner_executed = s.scanner_executed;
        row.malware_clearance = s.malware_clearance;
        row.decision = s.decision;
        row.outcome = s.outcome;
        row.reason = s.reason;
    }
}
} // namespace ap1
