// Checkpoint 3/10: model-free transport-binding negative harness.
//
// No sockets, DNS, TLS, files, models or clocks are used. A scripted "ground
// truth" stands in for what a real transport would have observed on the wire;
// two reference fetchers turn it into FetchEvidence:
//   * Honest : derives every flag from the ground truth (what a correct
//              adapter must do) and drives RestrictedFetchBudget per chunk.
//   * Naive  : copies assertions (tls_verified / peer_pinned / connected_ip)
//              without socket derivation and truncates at the byte ceiling.
//
// Scenario kinds:
//   guard    - behaviour production already enforces; must PASS in every mode.
//   contract - behaviour production deliberately does not yet enforce
//              (flags are caller assertions, not socket attestation). These
//              are INTENTIONAL RED. Default mode ("tripwire") passes only
//              while the gap is confirmed and fails with exit 3 as soon as the
//              gap closes, so the contract gets promoted. Mode "enforce"
//              requires the contract and exits 1 (RED) today.
// Exit codes: 0 pass, 1 contract violated (enforce mode), 2 usage/unknown
// scenario, 3 unexpected GREEN in tripwire mode.
#include <datapacket/RestrictedFetchBudget.h>
#include <datapacket/RetrievalPipeline.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
const std::string kUrl = "https://docs.example.org/research";
const std::string kHop2 = "https://cdn.example.net/object";
constexpr std::size_t kCap = 1024;

DataPacketManifest manifest() {
    DataPacketManifest m; m.id = 101; m.correlation_id = 303;
    m.items.push_back({7, kUrl, "text/plain", "research",
                       static_cast<std::uint32_t>(kCap)});
    return m;
}

// What a real transport would have observed (ground truth).
struct GroundHop {
    std::string url;
    std::vector<std::string> validated_answers; // DNS answers that passed policy
    std::string dialed_ip;                       // actual TCP peer
    std::string claimed_ip;                      // naive report; empty => dialed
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
    s.hops.push_back({kUrl, {"8.8.8.8"}, "8.8.8.8", "", true, true});
    return s;
}

enum class Mode { Honest, Naive };

struct Fetcher final : IRestrictedFetcher {
    Script script; Mode mode; std::atomic<bool>* raise_cancel = nullptr;
    unsigned calls = 0; std::size_t bytes_read = 0;
    Fetcher(Script s, Mode m) : script(std::move(s)), mode(m) {}
    bool acquire(const ManifestItem& item, const std::atomic<bool>& cancel,
                 FetchEvidence& out) override {
        ++calls; out = FetchEvidence{};
        for (const auto& g : script.hops) {
            NetworkHop h;
            h.url = g.url; h.resolved_ips = g.validated_answers;
            if (mode == Mode::Honest) {
                h.connected_ip = g.dialed_ip;
                h.tls_verified = g.chain_trusted && g.name_matches;
                bool in_set = false;
                for (const auto& a : g.validated_answers)
                    if (a == g.dialed_ip) in_set = true;
                h.peer_pinned = in_set;
            } else {
                h.connected_ip = g.claimed_ip.empty() ? g.dialed_ip : g.claimed_ip;
                h.tls_verified = true; h.peer_pinned = true; // assertions only
            }
            out.hops.push_back(h);
        }
        out.http_status = 200; out.response_mime = "text/plain";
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
            } else if (out.bytes.size() >= item.max_bytes) { // truncate silently
                sent += n; continue;
            }
            const std::size_t keep = honest ? n :
                std::min(n, static_cast<std::size_t>(item.max_bytes) - out.bytes.size());
            out.bytes.insert(out.bytes.end(), keep, 'a');
            bytes_read += keep; sent += n;
        }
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
    RetrievalPipeline pipeline(fetch, store, scanner, approver);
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
        g.hops.push_back({kHop2, {"1.1.1.1"}, "1.1.1.1", "", true, true});
        auto o = drive(g, Mode::Honest);
        return o.valid && o.admitted && o.last == ItemState::Admitted;
    }
    if (s == "honest_connected_outside_dns_set") {
        auto g = good_script(); g.hops[0].dialed_ip = "1.1.1.1";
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
        g.hops.push_back({kHop2, {"1.1.1.1"}, "10.0.0.7", "", true, true});
        return refused(drive(g, Mode::Honest));
    }
    if (s == "honest_stream_overrun_rejected") {
        auto g = good_script(); g.server_bytes = kCap * 4;
        auto o = drive(g, Mode::Honest);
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
        const bool ok = b.begin(kCap, lim, 100) && b.connected(101) &&
                        b.chunk(512, 102) && b.chunk(512, 103) &&
                        !b.chunk(1, 104) && b.failed();
        return ok && b.accepted_bytes() == kCap;
    }
    if (s == "budget_cancel_mid_stream")
        return b.begin(kCap, lim, 100) && b.connected(101) && b.chunk(100, 102) &&
               !b.chunk(100, 103, true) && b.failed() && b.accepted_bytes() == 100;
    if (s == "budget_slow_trickle_total_timeout")
        return b.begin(kCap, lim, 100) && b.connected(101) && b.chunk(1, 15000) &&
               b.chunk(1, 30000) && !b.chunk(1, 30101) && b.failed() &&
               b.accepted_bytes() == 2;
    return false;
}

// ---- contracts: INTENTIONAL RED until transport evidence is socket-derived -
// Each returns true when the CONTRACT is satisfied (nothing forged/partial admitted).
bool contract(const std::string& s) {
    Script g = good_script();
    if (s == "forged_peer_pin_dialed_ip_mismatch") {
        // Socket really connected to 1.1.1.1 (not a validated answer); adapter claims 8.8.8.8.
        g.hops[0].dialed_ip = "1.1.1.1"; g.hops[0].claimed_ip = "8.8.8.8";
    } else if (s == "forged_tls_hostname_mismatch") {
        g.hops[0].name_matches = false;      // certificate is for another name
    } else if (s == "forged_tls_untrusted_chain") {
        g.hops[0].chain_trusted = false;     // chain does not validate
    } else if (s == "forged_redirect_dns_rebind") {
        // Hop 2 re-resolved to a private peer at connect time; adapter reports public.
        g.hops.push_back({kHop2, {"1.1.1.1"}, "10.0.0.7", "1.1.1.1", true, true});
    } else if (s == "redirect_loop_revisits_url") {
        // Existing evidence fields are enough to see a loop: A -> B -> A -> B.
        GroundHop a = g.hops[0];
        GroundHop b{kHop2, {"1.1.1.1"}, "1.1.1.1", "", true, true};
        g.hops = {a, b, a, b};
    } else if (s == "stream_overrun_truncated_as_complete") {
        // Server sends 4x the ceiling; adapter silently truncates and reports success.
        g.server_bytes = kCap * 4;
    } else return false;
    return refused(drive(g, Mode::Naive));
}
bool is_guard(const std::string& s) {
    for (const char* n : {"honest_baseline", "honest_two_hop_redirect_admitted",
         "honest_connected_outside_dns_set", "honest_cert_hostname_mismatch",
         "honest_untrusted_chain", "honest_redirect_rebinds_private",
         "honest_stream_overrun_rejected", "pipeline_cancel_mid_stream",
         "budget_stream_ceiling", "budget_cancel_mid_stream",
         "budget_slow_trickle_total_timeout"})
        if (s == n) return true;
    return false;
}
bool is_contract(const std::string& s) {
    return s == "forged_peer_pin_dialed_ip_mismatch" ||
           s == "forged_tls_hostname_mismatch" || s == "forged_tls_untrusted_chain" ||
           s == "forged_redirect_dns_rebind" || s == "redirect_loop_revisits_url" ||
           s == "stream_overrun_truncated_as_complete";
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) return 2;
    const std::string s = argv[1];
    const bool enforce = argc == 3 && std::string(argv[2]) == "enforce";
    if (argc == 3 && !enforce) return 2;
    if (!is_contract(s)) {
        if (enforce || !is_guard(s)) return 2; // unknown scenario / guards have no enforce variant
        const bool ok = guard(s);
        std::cout << (ok ? "PASS" : "FAIL") << " transport binding guard " << s << '\n';
        return ok ? 0 : 1;
    }
    const bool satisfied = contract(s);
    if (enforce) {
        std::cout << (satisfied ? "PASS" : "RED") << " transport binding contract " << s << '\n';
        return satisfied ? 0 : 1;
    }
    if (satisfied) {
        std::cerr << "UNEXPECTED-GREEN transport binding contract " << s
                  << " - production now closes this gap; promote to enforced\n";
        return 3;
    }
    std::cout << "RED-CONFIRMED (intentional) transport binding contract " << s << '\n';
    return 0;
}
