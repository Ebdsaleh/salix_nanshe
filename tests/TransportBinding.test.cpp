// Checkpoints 3-4/10: model-free transport-binding harness and contract registry.
//
// No sockets, DNS, TLS, files, models or real clocks are used. A scripted
// "ground truth" stands in for what a real transport would have observed.
// Reference fetchers turn it into FetchEvidence:
//   * Honest     : an authentic transport. Holds the AttestationSigner, signs
//                  what it truly observed and drives RestrictedFetchBudget.
//   * Truncating : an authentic transport that stops at the byte ceiling and
//                  truthfully attests complete=false.
//   * Naive      : no authority. Asserts legacy claim fields only; its evidence
//                  carries no attestation (the CP3 "self-asserted" adapter).
//
// Contract registry (single source of truth, printed by --status):
//   Closed   - pipeline enforces it; the scenario must be satisfied (exit 1 if
//              a regression reopens it).
//   Open     - known gap with a runnable oracle; "tripwire": passes while the gap
//              is confirmed, exit 3 once closed so it must be promoted.
//   Deferred - requirement owned by a later checkpoint; no scenario yet.
// Registration in CMake passes expect=<status> and the binary fails (exit 4) if
// the registry disagrees, so test names/labels cannot silently drift.
// Exit codes: 0 pass, 1 contract/guard violated, 2 usage/unknown scenario,
// 3 unexpected GREEN for an Open contract, 4 registry/expectation mismatch.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/RestrictedFetchBudget.h>
#include <datapacket/RetrievalPipeline.h>
#include "TestClock.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
const std::string request_url = "https://docs.example.org/research";
const std::string redirect_url = "https://cdn.example.net/object";
constexpr std::size_t cap_bytes = 1024;

DataPacketManifest manifest() {
    DataPacketManifest m; m.id = 101; m.correlation_id = 303;
    m.items.push_back({7, request_url, "text/plain", "research",
                       static_cast<std::uint32_t>(cap_bytes)});
    return m;
}

// What a real transport would have observed (ground truth).
struct GroundHop {
    std::string url;
    std::vector<std::string> validated_answers; // DNS answers that passed policy
    std::string actual_peer_ip;                  // actual TCP peer (socket truth)
    std::string claimed_ip;                      // naive report; empty => actual peer
    bool chain_trusted = true;                   // certificate chain valid
    bool name_matches = true;                    // certificate SAN matches host
};
struct Script {
    std::vector<GroundHop> hops;
    std::size_t server_bytes = 5;   // bytes the server really sends
    std::size_t chunk = 512;
    bool cancel_mid_stream = false;
};
Script good_script() {
    Script s;
    s.hops.push_back({request_url, {"8.8.8.8"}, "8.8.8.8", "", true, true});
    return s;
}

enum class Mode { Honest, Naive, Truncating };
ManualClock& test_clock() {
    static ManualClock c(5000);
    return c;
}
AttestationSigner& signer() {
    static AttestationSigner s(std::vector<std::uint8_t>(32, 0xA5), test_clock());
    return s;
}
const HmacAttestationVerifier& verifier() {
    static HmacAttestationVerifier v(std::vector<std::uint8_t>(32, 0xA5));
    return v;
}

struct Fetcher final : IRestrictedFetcher {
    Script script; Mode mode; std::atomic<bool>* raise_cancel = nullptr;
    unsigned calls = 0; std::size_t bytes_read = 0;
    Fetcher(Script s, Mode m) : script(std::move(s)), mode(m) {}
    bool acquire(const FetchRequest& request, const std::atomic<bool>& cancel,
                 FetchEvidence& out) override {
        const ManifestItem& item = request.item;
        ++calls; out = FetchEvidence{};
        TransportObservation obs;
        obs.manifest_id = 101; obs.correlation_id = 303; obs.item_id = item.id;
        for (const auto& g : script.hops) {
            NetworkHop h; // UNTRUSTED claims, never consulted by the pipeline
            h.url = g.url; h.resolved_ips = g.validated_answers;
            h.connected_ip = g.claimed_ip.empty() ? g.actual_peer_ip : g.claimed_ip;
            h.tls_verified = true; h.peer_pinned = true;
            out.hops.push_back(h);
            AttestedHop a; // what a real transport would truly have observed
            a.url = g.url; a.resolved_ips = g.validated_answers;
            a.dialed_ip = g.validated_answers.empty() ? "" : g.validated_answers.front();
            a.connected_ip = g.actual_peer_ip;
            a.tls_chain_validated = g.chain_trusted;
            a.tls_hostname_validated = g.name_matches;
            obs.hops.push_back(a);
        }
        out.http_status = 200; out.response_mime = "text/plain";
        obs.http_status = 200; obs.response_mime = "text/plain";
        RestrictedFetchBudget budget; RestrictedFetchLimits limits;
        std::uint64_t t = 1000;
        const bool honest = mode == Mode::Honest;
        if (honest && (!budget.begin(item.max_bytes, limits, t) ||
                       !budget.connected(++t))) { out = FetchEvidence{}; return false; }
        std::size_t sent = 0;
        while (sent < script.server_bytes) {
            const std::size_t n = std::min(script.chunk, script.server_bytes - sent);
            if (raise_cancel && sent > 0) raise_cancel->store(true);
            if (honest) {
                if (!budget.chunk(n, ++t, cancel.load())) { out = FetchEvidence{}; return false; }
            } else if (out.bytes.size() >= item.max_bytes) { // silently truncate
                sent += n; continue;
            }
            const std::size_t keep = honest ? n :
                std::min(n, static_cast<std::size_t>(item.max_bytes) - out.bytes.size());
            out.bytes.insert(out.bytes.end(), keep, 'a');
            bytes_read += keep; sent += n;
        }
        obs.complete = script.server_bytes <= item.max_bytes;
        if (mode != Mode::Naive)
            out.attested = signer().issue(obs, out.bytes, out.attestation);
        return true;
    }
};
struct Store final : IQuarantineStore {
    std::vector<std::uint8_t> copy; bool staged = false;
    bool stage(const std::vector<std::uint8_t>& b, std::string& token) override {
        staged = true; copy = b; token = "q"; return true;
    }
    bool read_immutable(const std::string&, std::vector<std::uint8_t>& o) override {
        o = copy; return true;
    }
};
struct Scanner final : IContentScanner {
    unsigned calls = 0;
    ScanEvidence scan(const std::vector<std::uint8_t>&) override {
        ++calls; return {ScanResult::Clean, "mock-scanner", "fixture-v1"};
    }
};
struct Approver final : IAdmission {
    bool exact_hash_approved(std::uint64_t, const Digest&, const std::string&) override { return true; }
};

struct Outcome { bool admitted = false, held_or_rejected = false, staged = false;
                 unsigned scans = 0, fetches = 0; bool valid = false; ItemState last{}; };
Outcome drive(Script script, Mode mode, bool cancel_in_acquire = false) {
    Fetcher fetch(std::move(script), mode);
    Store store; Scanner scanner; Approver approver;
    std::atomic<bool> cancel{false};
    if (cancel_in_acquire) fetch.raise_cancel = &cancel;
    NonceLedger ledger(test_clock(), ReplayPolicy{});
    RetrievalPipeline pipeline(fetch, store, scanner, approver, verifier(), ledger);
    const auto r = pipeline.submit(manifest(), cancel).get();
    Outcome o; o.valid = r.valid; o.admitted = !r.admitted.empty();
    o.staged = store.staged; o.scans = scanner.calls; o.fetches = fetch.calls;
    if (!r.report.events().empty()) {
        o.last = r.report.events().back().state;
        o.held_or_rejected = o.last == ItemState::Rejected || o.last == ItemState::Held;
    }
    return o;
}
bool refused(const Outcome& o) { return o.valid && !o.admitted && o.held_or_rejected; }

// ---- guards: production behaviour that must keep holding ------------------
bool guard(const std::string& s) {
    if (s == "honest_baseline") {
        auto o = drive(good_script(), Mode::Honest);
        return o.valid && o.admitted && o.last == ItemState::Admitted;
    }
    if (s == "honest_two_hop_redirect_admitted") {
        auto g = good_script();
        g.hops.push_back({redirect_url, {"1.1.1.1"}, "1.1.1.1", "", true, true});
        auto o = drive(g, Mode::Honest);
        return o.valid && o.admitted && o.last == ItemState::Admitted;
    }
    if (s == "honest_connected_outside_dns_set") {
        auto g = good_script(); g.hops[0].actual_peer_ip = "1.1.1.1";
        return refused(drive(g, Mode::Honest));
    }
    if (s == "honest_cert_hostname_mismatch") {
        auto g = good_script(); g.hops[0].name_matches = false;
        return refused(drive(g, Mode::Honest));
    }
    if (s == "honest_untrusted_chain") {
        auto g = good_script(); g.hops[0].chain_trusted = false;
        return refused(drive(g, Mode::Honest));
    }
    if (s == "honest_redirect_rebinds_private") {
        auto g = good_script();
        g.hops.push_back({redirect_url, {"1.1.1.1"}, "10.0.0.7", "", true, true});
        return refused(drive(g, Mode::Honest));
    }
    if (s == "honest_stream_overrun_rejected") {
        auto g = good_script(); g.server_bytes = cap_bytes * 4;
        auto o = drive(g, Mode::Honest);
        return refused(o) && !o.staged && o.scans == 0;
    }
    if (s == "honest_cancel_mid_stream_stops_transport") {
        auto g = good_script(); g.server_bytes = 1000; g.chunk = 100;
        auto o = drive(g, Mode::Honest, true);
        return refused(o) && !o.staged && o.scans == 0;
    }
    if (s == "pipeline_cancel_mid_stream") {
        auto g = good_script(); g.server_bytes = 1000; g.chunk = 100;
        auto o = drive(g, Mode::Naive, true);
        return o.valid && !o.admitted && o.last == ItemState::Held &&
               !o.staged && o.scans == 0;
    }
    RestrictedFetchBudget b; RestrictedFetchLimits lim;
    if (s == "budget_stream_ceiling") {
        const bool ok = b.begin(cap_bytes, lim, 100) && b.connected(101) &&
                        b.chunk(512, 102) && b.chunk(512, 103) &&
                        !b.chunk(1, 104) && b.failed();
        return ok && b.accepted_bytes() == cap_bytes;
    }
    if (s == "budget_cancel_mid_stream")
        return b.begin(cap_bytes, lim, 100) && b.connected(101) && b.chunk(100, 102) &&
               !b.chunk(100, 103, true) && b.failed() && b.accepted_bytes() == 100;
    if (s == "budget_slow_trickle_total_timeout")
        return b.begin(cap_bytes, lim, 100) && b.connected(101) && b.chunk(1, 15000) &&
               b.chunk(1, 30000) && !b.chunk(1, 30101) && b.failed() &&
               b.accepted_bytes() == 2;
    return false;
}
bool is_guard(const std::string& s) {
    for (const char* n : {"honest_baseline", "honest_two_hop_redirect_admitted",
         "honest_connected_outside_dns_set", "honest_cert_hostname_mismatch",
         "honest_untrusted_chain", "honest_redirect_rebinds_private",
         "honest_stream_overrun_rejected", "honest_cancel_mid_stream_stops_transport",
         "pipeline_cancel_mid_stream", "budget_stream_ceiling",
         "budget_cancel_mid_stream", "budget_slow_trickle_total_timeout"})
        if (s == n) return true;
    return false;
}

// ---- contract registry ------------------------------------------------------
enum class Status { Closed, Open, Deferred };
struct Row { const char* id; Status status; const char* owner; const char* note; };
// Closed rows: scope is the PIPELINE TRUST BOUNDARY (unauthenticated or tampered
// claims are not admitted). They do NOT prove a real transport derives its
// observations from live sockets; that stays Deferred below.
const Row registry[] = {
    {"forged_peer_pin_dialed_ip_mismatch", Status::Closed, "CP4",
     "self-asserted peer pin without attestation is refused"},
    {"forged_tls_hostname_mismatch", Status::Closed, "CP4",
     "self-asserted TLS result without attestation is refused"},
    {"forged_tls_untrusted_chain", Status::Closed, "CP4",
     "self-asserted TLS result without attestation is refused"},
    {"forged_redirect_dns_rebind", Status::Closed, "CP4",
     "self-asserted redirect evidence without attestation is refused"},
    {"redirect_loop_revisits_url", Status::Closed, "CP4",
     "authentic attested chain that revisits a URL is refused by the pipeline"},
    {"stream_overrun_truncated_as_complete", Status::Closed, "CP4",
     "truncating adapter without attestation is refused"},
    {"stream_overrun_attested_incomplete", Status::Closed, "CP4",
     "authentic attestation with complete=false is refused"},
    {"stream_ceiling_enforced_before_buffering", Status::Closed, "CP5",
     "BoundedFetchDriver rejects oversized transfers before buffering; scripted stream, not a socket"},
    {"cancel_stops_reads_after_signal", Status::Closed, "CP5",
     "BoundedFetchDriver issues zero reads after cancel is observed; scripted stream, not a socket"},
    {"dns_validate_then_dial_validated_ip", Status::Deferred, "CP6",
     "resolver abstraction and pin policy; rebinding at the resolver"},
    {"per_hop_redirect_revalidation_in_transport", Status::Deferred, "CP7",
     "transport-side redirect state machine; pipeline only re-checks the result"},
    {"fetcher_interface_carries_manifest_context", Status::Deferred, "owner decision",
     "RESOLVED in CP6: acquire() takes a pipeline-built FetchRequest"},
    {"socket_derived_observations", Status::Deferred, "post-CP10 (owner-gated)",
     "real Windows adapter must populate observations from live TCP/TLS; unproven"},
    {"signer_isolation_and_asymmetric_scheme", Status::Deferred, "post-CP10 (owner-gated)",
     "in-process key holders can still forge; isolate signer, verify-only pipeline"},
};
const Row* find(const std::string& id) {
    for (const auto& r : registry) if (id == r.id) return &r;
    return nullptr;
}
const char* name(Status s) {
    return s == Status::Closed ? "CLOSED" : s == Status::Open ? "OPEN" : "DEFERRED";
}

// Scripted connection stream for driver contracts (no sockets).
struct ScriptedStream final : IConnectionStream {
    std::size_t available = 0, served = 0, reads = 0, reads_after_signal = 0, max_request = 0;
    std::size_t cancel_after_reads = 0;      // 0 = never
    std::atomic<bool>* cancel = nullptr;
    bool connect(const ManifestItem&, StreamConnected& info) override {
        AttestedHop h;
        h.url = request_url; h.resolved_ips = {"8.8.8.8"};
        h.dialed_ip = "8.8.8.8"; h.connected_ip = "8.8.8.8";
        h.tls_chain_validated = true; h.tls_hostname_validated = true;
        info.hops = {h}; info.http_status = 200; info.response_mime = "text/plain";
        return true;
    }
    StreamRead read(std::uint8_t* buf, std::size_t capacity) override {
        ++reads;
        max_request = std::max(max_request, capacity);
        if (cancel && cancel->load()) ++reads_after_signal;
        if (served >= available) return {StreamState::EndOfStream, 0};
        const std::size_t n = std::min(capacity, available - served);
        for (std::size_t i = 0; i < n; ++i) buf[i] = 'x';
        served += n;
        if (cancel && cancel_after_reads != 0 && reads == cancel_after_reads) cancel->store(true);
        return {StreamState::Data, n};
    }
};
bool driver_contract(const std::string& s) {
    ManualClock clock(1000);
    AttestationSigner signer(std::vector<std::uint8_t>(32, 0x77), clock);
    BoundedFetchDriver driver(clock, signer, RestrictedFetchLimits{}, 256);
    ManifestItem item{7, request_url, "text/plain", "research", static_cast<std::uint32_t>(cap_bytes)};
    std::atomic<bool> cancel{false};
    FetchEvidence ev;
    ScriptedStream st;
    if (s == "stream_ceiling_enforced_before_buffering") {
        st.available = cap_bytes * 16;       // server keeps sending far past the ceiling
        const auto r = driver.fetch(FetchRequest{101, 303, item}, st, cancel, ev);
        // Never asked for more than one byte beyond the ceiling, and kept nothing.
        return r == FetchOutcome::Oversized && ev.bytes.empty() && !ev.attested &&
               st.served <= cap_bytes + 1 + 256 && st.max_request <= 256;
    }
    if (s == "cancel_stops_reads_after_signal") {
        st.available = cap_bytes; st.cancel = &cancel; st.cancel_after_reads = 2;
        const auto r = driver.fetch(FetchRequest{101, 303, item}, st, cancel, ev);
        return r == FetchOutcome::Cancelled && st.reads == 2 && st.reads_after_signal == 0 &&
               ev.bytes.empty() && !ev.attested;
    }
    return false;
}

// ---- contracts: return true when the CONTRACT is satisfied ------------------
bool contract(const std::string& s) {
    if (s == "stream_ceiling_enforced_before_buffering" ||
        s == "cancel_stops_reads_after_signal") return driver_contract(s);
    Script g = good_script();
    Mode mode = Mode::Naive;
    if (s == "forged_peer_pin_dialed_ip_mismatch") {
        g.hops[0].actual_peer_ip = "1.1.1.1"; g.hops[0].claimed_ip = "8.8.8.8";
    } else if (s == "forged_tls_hostname_mismatch") {
        g.hops[0].name_matches = false;
    } else if (s == "forged_tls_untrusted_chain") {
        g.hops[0].chain_trusted = false;
    } else if (s == "forged_redirect_dns_rebind") {
        g.hops.push_back({redirect_url, {"1.1.1.1"}, "10.0.0.7", "1.1.1.1", true, true});
    } else if (s == "redirect_loop_revisits_url") {
        // Authentic transport truthfully attests A -> B -> A -> B; only the
        // pipeline's own chain policy can refuse it.
        GroundHop a = g.hops[0];
        GroundHop b{redirect_url, {"1.1.1.1"}, "1.1.1.1", "", true, true};
        g.hops = {a, b, a, b};
        mode = Mode::Honest;
    } else if (s == "stream_overrun_truncated_as_complete") {
        g.server_bytes = cap_bytes * 4;
    } else if (s == "stream_overrun_attested_incomplete") {
        g.server_bytes = cap_bytes * 4; mode = Mode::Truncating;
    } else return false;
    return refused(drive(g, mode));
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string s = argv[1];
    if (s == "--status") {
        unsigned n[3] = {0, 0, 0};
        for (const auto& r : registry) {
            ++n[static_cast<int>(r.status)];
            std::cout << "CONTRACT " << name(r.status) << ' ' << r.id << " owner=" << r.owner
                      << " :: " << r.note << '\n';
        }
        std::cout << "CONTRACT_SUMMARY closed=" << n[0] << " open=" << n[1]
                  << " deferred=" << n[2] << '\n';
        return 0;
    }
    bool enforce = false; const char* expect = nullptr;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "enforce") enforce = true;
        else if (a.rfind("expect=", 0) == 0) expect = argv[i] + 7;
        else return 2;
    }
    if (is_guard(s)) {
        if (enforce || expect) return 2;
        const bool ok = guard(s);
        std::cout << (ok ? "PASS" : "FAIL") << " transport binding guard " << s << '\n';
        return ok ? 0 : 1;
    }
    const Row* row = find(s);
    if (!row || row->status == Status::Deferred) return 2; // deferred rows have no scenario
    if (expect && std::string(expect) != (row->status == Status::Closed ? "closed" : "open")) {
        std::cerr << "REGISTRY-MISMATCH " << s << " is " << name(row->status) << '\n';
        return 4;
    }
    const bool satisfied = contract(s);
    if (row->status == Status::Closed || enforce) {
        std::cout << (satisfied ? "PASS" : "RED") << " transport binding contract (" << name(row->status)
                  << ") " << s << '\n';
        return satisfied ? 0 : 1;
    }
    if (satisfied) {
        std::cerr << "UNEXPECTED-GREEN open contract " << s
                  << " - production now closes this gap; promote to Closed\n";
        return 3;
    }
    std::cout << "OPEN-CONFIRMED (tripwire) transport binding contract " << s << '\n';
    return 0;
}
