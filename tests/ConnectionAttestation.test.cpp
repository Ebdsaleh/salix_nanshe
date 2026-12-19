// Checkpoint 4/10: ConnectionAttestation primitives and the pipeline trust
// boundary. Model-free: no sockets, DNS, TLS, files, models or clocks.
// Scenario names starting "tamper_" mutate one field AFTER signing; each must
// fail verification. "pipeline_" scenarios run the real RetrievalPipeline.
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/RedirectPolicy.h>
#include <datapacket/RetrievalPipeline.h>
#include "TestClock.h"
#include <functional>
#include <iostream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
using namespace salix::datapacket;
namespace {
template <typename T, typename = void> struct HasIssue : std::false_type {};
template <typename T> struct HasIssue<T, std::void_t<decltype(std::declval<T&>().issue(
    std::declval<const TransportObservation&>(), std::declval<const std::vector<std::uint8_t>&>(),
    std::declval<ConnectionAttestation&>()))>> : std::true_type {};
template <typename T, typename = void> struct HasVerify : std::false_type {};
template <typename T> struct HasVerify<T, std::void_t<decltype(std::declval<const T&>().verify(
    std::declval<const ConnectionAttestation&>()))>> : std::true_type {};
using Bytes = std::vector<std::uint8_t>;
const std::string request_url = "https://docs.example.org/research";
const std::string redirect_url = "https://cdn.example.net/object";

Bytes bytes_of(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string hex(const Digest& d) {
    static const char* k = "0123456789abcdef"; std::string o;
    for (auto b : d) { o += k[b >> 4]; o += k[b & 15]; }
    return o;
}
ManualClock& test_clock() {
    static ManualClock c(5000);
    return c;
}
AttestationSigner& signer() {
    static AttestationSigner s(Bytes(32, 0x11), test_clock());
    return s;
}
AttestationSigner& other_signer() {
    static AttestationSigner s(Bytes(32, 0x22), test_clock());
    return s;
}
AttestationSigner& ahead_signer() { // signs with a clock 10 s ahead of the verifier side
    static ManualClock ahead(15000);
    static AttestationSigner s(Bytes(32, 0x11), ahead);
    return s;
}
const HmacAttestationVerifier& verifier() {
    static HmacAttestationVerifier v(Bytes(32, 0x11));
    return v;
}
const HmacAttestationVerifier& other_verifier() {
    static HmacAttestationVerifier v(Bytes(32, 0x22));
    return v;
}
DataPacketManifest manifest() {
    DataPacketManifest m; m.id = 101; m.correlation_id = 303;
    m.items.push_back({7, request_url, "text/plain", "research", 1024});
    return m;
}
TransportObservation good_obs() {
    TransportObservation o;
    o.manifest_id = 101; o.correlation_id = 303; o.item_id = 7;
    AttestedHop h;
    h.url = request_url; h.resolved_ips = {"8.8.8.8"}; h.dialed_ip = "8.8.8.8";
    h.connected_ip = "8.8.8.8"; h.tls_chain_validated = h.tls_hostname_validated = true;
    o.hops.push_back(h);
    o.http_status = 200; o.response_mime = "text/plain"; o.complete = true;
    return o;
}
const Bytes body_bytes = {'h', 'e', 'l', 'l', 'o'};

// ---- primitive tests --------------------------------------------------------
bool tamper(const std::function<void(ConnectionAttestation&)>& f) {
    ConnectionAttestation a;
    if (!signer().issue(good_obs(), body_bytes, a) || !verifier().verify(a)) return false;
    f(a);
    return !verifier().verify(a);
}
bool primitive(const std::string& s) {
    if (s == "hmac_rfc4231_case1")
        return hex(hmac_sha256(Bytes(20, 0x0b), bytes_of("Hi There"))) ==
               "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7";
    if (s == "hmac_rfc4231_case2")
        return hex(hmac_sha256(bytes_of("Jefe"), bytes_of("what do ya want for nothing?"))) ==
               "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843";
    if (s == "hmac_rfc4231_long_key")
        return hex(hmac_sha256(Bytes(131, 0xaa),
                   bytes_of("Test Using Larger Than Block-Size Key - Hash Key First"))) ==
               "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54";
    if (s == "roundtrip") {
        ConnectionAttestation a;
        return signer().issue(good_obs(), body_bytes, a) && verifier().verify(a) &&
               a.content_size == body_bytes.size() && equal_digest(a.content_sha256, sha256(body_bytes)) &&
               a.nonce != 0;
    }
    if (s == "short_key_fails_closed") {
        AttestationSigner weak_signer(Bytes(31, 1), test_clock()); HmacAttestationVerifier weak_verifier(Bytes(31, 1));
        ConnectionAttestation a;
        a.nonce = 1;
        return !weak_signer.valid() && !weak_verifier.valid() &&
               !weak_signer.issue(good_obs(), body_bytes, a) && !weak_verifier.verify(a);
    }
    if (s == "default_verifier_rejects") {
        ConnectionAttestation a; IAttestationVerifier none;
        return signer().issue(good_obs(), body_bytes, a) && !none.verify(a);
    }
    if (s == "wrong_key_rejected") {
        ConnectionAttestation a;
        return other_signer().issue(good_obs(), body_bytes, a) && !verifier().verify(a) &&
               other_verifier().verify(a);
    }
    if (s == "isolation_types_unrelated") {
        static_assert(!std::is_base_of<IAttestationVerifier, AttestationSigner>::value, "signer must not be a verifier");
        static_assert(!std::is_base_of<AttestationSigner, HmacAttestationVerifier>::value, "verifier must not be a signer");
        static_assert(!std::is_convertible<HmacAttestationVerifier*, AttestationSigner*>::value, "no conversion to signer");
        static_assert(!std::is_convertible<AttestationSigner*, IAttestationVerifier*>::value, "signer is not injectable as verifier");
        static_assert(!std::is_copy_constructible<AttestationSigner>::value &&
                      !std::is_copy_constructible<HmacAttestationVerifier>::value, "key holders are not copyable");
        return true;
    }
    if (s == "isolation_verifier_has_no_issue") {
        static_assert(!HasIssue<HmacAttestationVerifier>::value, "verifier must have no issue()");
        static_assert(HasIssue<AttestationSigner>::value, "detector self-check");
        return true;
    }
    if (s == "isolation_no_downcast_from_verifier") {
        const IAttestationVerifier& handed = verifier();
        const auto* as_signer = dynamic_cast<const AttestationSigner*>(&handed);
        const auto* as_hmac = dynamic_cast<const HmacAttestationVerifier*>(&handed);
        return as_signer == nullptr && as_hmac != nullptr; // concrete verifier only, never a signer
    }
    if (s == "isolation_signer_cannot_verify") {
        static_assert(!HasVerify<AttestationSigner>::value, "signer must not verify");
        static_assert(HasVerify<HmacAttestationVerifier>::value, "detector self-check");
        return true;
    }
    if (s == "tamper_connected_ip") return tamper([](auto& a) { a.observed.hops[0].connected_ip = "1.1.1.1"; });
    if (s == "tamper_dialed_ip") return tamper([](auto& a) { a.observed.hops[0].dialed_ip = "1.1.1.1"; });
    if (s == "tamper_tls_chain") return tamper([](auto& a) { a.observed.hops[0].tls_chain_validated = false; });
    if (s == "tamper_tls_hostname") return tamper([](auto& a) { a.observed.hops[0].tls_hostname_validated = false; });
    if (s == "tamper_complete") return tamper([](auto& a) { a.observed.complete = false; });
    if (s == "tamper_status") return tamper([](auto& a) { a.observed.http_status = 302; });
    if (s == "tamper_hop_resolved_at") return tamper([](auto& a) { a.observed.hops[0].resolved_at_ms += 1; });
    if (s == "tamper_hop_dialed_at") return tamper([](auto& a) { a.observed.hops[0].dialed_at_ms += 1; });
    if (s == "tamper_hop_redirect_status") return tamper([](auto& a) { a.observed.hops[0].redirect_status = 302; });
    if (s == "tamper_hop_location") return tamper([](auto& a) { a.observed.hops[0].location = "/forged"; });
    if (s == "tamper_issued_at") return tamper([](auto& a) { a.issued_at_ms += 1; });
    if (s == "tamper_nonce") return tamper([](auto& a) { a.nonce += 1; });
    if (s == "tamper_content_hash") return tamper([](auto& a) { a.content_sha256[0] ^= 1; });
    if (s == "tamper_content_size") return tamper([](auto& a) { a.content_size += 1; });
    if (s == "tamper_item_id") return tamper([](auto& a) { a.observed.item_id = 8; });
    if (s == "tamper_manifest_id") return tamper([](auto& a) { a.observed.manifest_id = 102; });
    if (s == "tamper_hop_url") return tamper([](auto& a) { a.observed.hops[0].url = redirect_url; });
    if (s == "tamper_resolved_ips") return tamper([](auto& a) { a.observed.hops[0].resolved_ips.push_back("1.1.1.1"); });
    if (s == "tamper_mime") return tamper([](auto& a) { a.observed.response_mime = "image/png"; });
    if (s == "tamper_tag") return tamper([](auto& a) { a.tag[31] ^= 0x80; });
    if (s == "tamper_extra_hop") return tamper([](auto& a) { a.observed.hops.push_back(a.observed.hops[0]); });
    if (s == "issue_limits") {
        ConnectionAttestation a; auto o = good_obs();
        o.hops.clear();                                         // no hops
        if (signer().issue(o, body_bytes, a)) return false;
        // Copy the prototype first: assign(n, value) must not receive a reference into the
        // vector it modifies (sequence-container precondition; the MSVC Debug STL asserts).
        const AttestedHop proto = good_obs().hops[0];
        o = good_obs(); o.hops.assign(MaxAttestedHops, proto);
        if (!signer().issue(o, body_bytes, a)) return false;          // exactly the maximum is accepted
        o = good_obs(); o.hops.assign(MaxAttestedHops + 1, proto);
        if (signer().issue(o, body_bytes, a)) return false;           // too many hops
        o = good_obs(); o.hops[0].url = "https://" + std::string(3000, 'a') + ".org/";
        if (signer().issue(o, body_bytes, a)) return false;           // oversized field
        o = good_obs(); o.hops[0].resolved_ips.assign(MaxAttestedAddresses + 1, "8.8.8.8");
        if (signer().issue(o, body_bytes, a)) return false;
        o = good_obs(); o.hops[0].location.assign(MaxLocationBytes, 'a');
        if (!signer().issue(o, body_bytes, a)) return false;          // exactly the Location limit is signable
        o = good_obs(); o.hops[0].location.assign(MaxLocationBytes + 1, 'a');
        if (signer().issue(o, body_bytes, a)) return false;           // one past it is not
        return !signer().issue(good_obs(), Bytes(1024 * 1024 + 1, 'x'), a) &&
               signer().issue(good_obs(), Bytes(1024 * 1024, 'x'), a);
    }
    if (s == "nonce_unique") {
        ConnectionAttestation a, b;
        return signer().issue(good_obs(), body_bytes, a) && signer().issue(good_obs(), body_bytes, b) &&
               a.nonce != b.nonce && a.tag != b.tag;
    }
    if (s == "body_deterministic") {
        ConnectionAttestation a; Bytes x, y;
        return signer().issue(good_obs(), body_bytes, a) && encode_attestation_body(a, x) &&
               encode_attestation_body(a, y) && x == y && x.size() > 60 &&
               x[0] == 'N' && x[1] == 'A' && x[2] == 'T' && x[3] == '1';
    }
    return false;
}

// ---- pipeline tests -----------------------------------------------------
struct Transport final : IRestrictedFetcher {
    TransportObservation obs = good_obs();
    Bytes body = body_bytes;
    AttestationSigner* signer = &::signer();
    bool sign = true;
    bool cache = false; bool have = false; FetchEvidence cached;
    std::function<void(FetchEvidence&)> post;
    bool acquire(const FetchRequest&, const std::atomic<bool>&, FetchEvidence& out) override {
        if (cache && have) { out = cached; return true; }
        out = FetchEvidence{};
        out.bytes = body;
        // Untrusted legacy claims. The pipeline must not need or trust them.
        out.response_mime = "text/plain"; out.http_status = 200;
        out.hops = {{request_url, {"8.8.8.8"}, "8.8.8.8", true, true}};
        if (sign) out.attested = signer->issue(obs, body, out.attestation);
        if (post) post(out);
        cached = out; have = true;
        return true;
    }
};
struct Store final : IQuarantineStore {
    Bytes copy; bool staged = false;
    bool stage(const Bytes& b, std::string& t) override { staged = true; copy = b; t = "q"; return true; }
    bool read_immutable(const std::string&, Bytes& o) override { o = copy; return true; }
};
struct Scan final : IContentScanner {
    ScanEvidence scan(const Bytes&) override { return {ScanResult::Clean, "mock", "v1"}; }
};
struct Yes final : IAdmission {
    bool exact_hash_approved(std::uint64_t, const Digest&, const std::string&) override { return true; }
};
struct Result { bool admitted = false, refused = false, staged = false; };
Result run(Transport& t, const IAttestationVerifier& v, unsigned times = 1,
           NonceLedger* shared = nullptr) {
    Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
    NonceLedger local(test_clock(), ReplayPolicy{});
    RetrievalPipeline p(t, store, scan, yes, v, shared ? *shared : local);
    Result r;
    for (unsigned i = 0; i < times; ++i) {
        const auto out = p.submit(manifest(), cancel).get();
        r.admitted = out.valid && !out.admitted.empty();
        const auto& ev = out.report.events();
        r.refused = out.valid && out.admitted.empty() && !ev.empty() &&
                    (ev.back().state == ItemState::Rejected || ev.back().state == ItemState::Held);
    }
    r.staged = store.staged;
    return r;
}
// Refused and nothing reached quarantine.
bool refused_clean(const std::function<void(Transport&)>& f, const IAttestationVerifier& v = verifier()) {
    Transport t; f(t);
    const auto r = run(t, v);
    return r.refused && !r.admitted && !r.staged;
}
bool pipeline(const std::string& s) {
    if (s == "pipeline_authentic_admitted") {
        Transport t; const auto r = run(t, verifier());
        return r.admitted && r.staged;
    }
    if (s == "pipeline_missing_attestation") return refused_clean([](Transport& t) { t.sign = false; });
    if (s == "pipeline_legacy_claims_ignored")
        // Claims all say "perfect" but there is no attestation: refused.
        return refused_clean([](Transport& t) { t.sign = false; });
    if (s == "pipeline_legacy_claims_not_needed") {
        // Valid attestation, garbage legacy claims: still admitted => claims unused.
        Transport t;
        t.post = [](FetchEvidence& e) {
            e.hops = {{"http://evil.example/", {"10.0.0.1"}, "127.0.0.1", false, false}};
            e.response_mime = "application/x-bogus"; e.http_status = 500;
        };
        return run(t, verifier()).admitted;
    }
    if (s == "pipeline_forged_tag") return refused_clean([](Transport& t) {
        t.post = [](FetchEvidence& e) { e.attestation.tag[0] ^= 1; }; });
    if (s == "pipeline_wrong_key") return refused_clean([](Transport& t) { t.signer = &other_signer(); });
    if (s == "pipeline_swapped_bytes") return refused_clean([](Transport& t) {
        t.post = [](FetchEvidence& e) { e.bytes = {'h', 'e', 'l', 'l', 'X'}; }; });
    if (s == "pipeline_wrong_item") return refused_clean([](Transport& t) { t.obs.item_id = 8; });
    if (s == "pipeline_wrong_manifest") return refused_clean([](Transport& t) { t.obs.manifest_id = 999; });
    if (s == "pipeline_wrong_correlation") return refused_clean([](Transport& t) { t.obs.correlation_id = 999; });
    if (s == "pipeline_replay_nonce") {
        Transport t; t.cache = true;           // same signed evidence offered twice
        Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
        NonceLedger ledger(test_clock(), ReplayPolicy{});
        RetrievalPipeline p(t, store, scan, yes, verifier(), ledger);
        const auto first = p.submit(manifest(), cancel).get();
        const auto second = p.submit(manifest(), cancel).get();
        return first.valid && !first.admitted.empty() && second.valid && second.admitted.empty();
    }
    if (s == "pipeline_replay_across_pipelines") {
        Transport t; t.cache = true;           // one ledger shared by two pipelines
        NonceLedger shared(test_clock(), ReplayPolicy{});
        const auto first = run(t, verifier(), 1, &shared);
        const auto second = run(t, verifier(), 1, &shared);
        return first.admitted && second.refused && !second.admitted && shared.size() == 1;
    }
    if (s == "pipeline_expired_attestation") {
        test_clock().now = 5000;
        Transport t; ReplayPolicy policy;
        t.post = [&](FetchEvidence&) { test_clock().now += policy.lifetime_ms + 1; };
        const bool ok = refused_clean([&](Transport& x) { x.post = t.post; });
        test_clock().now = 5000;
        return ok;
    }
    if (s == "pipeline_future_timestamp")
        return refused_clean([](Transport& t) { t.signer = &ahead_signer(); });
    if (s == "pipeline_ledger_full_refused") {
        ReplayPolicy tiny; tiny.max_entries = 1;
        NonceLedger ledger(test_clock(), tiny);
        if (ledger.consume(900, test_clock().now) != ReplayVerdict::Accepted) return false;
        Transport t; const auto r = run(t, verifier(), 1, &ledger);
        return r.refused && !r.admitted && !r.staged && ledger.size() == 1;
    }
    if (s == "pipeline_invalid_ledger_refused") {
        ReplayPolicy bad; bad.max_entries = 0;
        NonceLedger ledger(test_clock(), bad);
        Transport t; const auto r = run(t, verifier(), 1, &ledger);
        return !ledger.valid() && r.refused && !r.admitted && !r.staged;
    }
    if (s == "pipeline_clock_regression_refused") {
        ManualClock ledger_clock(6000);
        NonceLedger ledger(ledger_clock, ReplayPolicy{});
        if (ledger.consume(901, 6000) != ReplayVerdict::Accepted) return false;
        ledger_clock.now = 5000;               // clock went backwards
        Transport t; const auto r = run(t, verifier(), 1, &ledger);
        return r.refused && !r.admitted && !r.staged && ledger.size() == 1;
    }
    if (s == "pipeline_policy_failure_does_not_consume_nonce") {
        NonceLedger ledger(test_clock(), ReplayPolicy{});
        Transport t; t.obs.hops[0].tls_chain_validated = false;
        const auto r = run(t, verifier(), 1, &ledger);
        return r.refused && ledger.size() == 0;
    }
    if (s == "pipeline_tls_chain_false") return refused_clean([](Transport& t) { t.obs.hops[0].tls_chain_validated = false; });
    if (s == "pipeline_tls_hostname_false") return refused_clean([](Transport& t) { t.obs.hops[0].tls_hostname_validated = false; });
    if (s == "pipeline_dialed_not_in_answers") return refused_clean([](Transport& t) {
        t.obs.hops[0].dialed_ip = "1.1.1.1"; t.obs.hops[0].connected_ip = "1.1.1.1"; });
    if (s == "pipeline_connected_ne_dialed") return refused_clean([](Transport& t) {
        t.obs.hops[0].resolved_ips = {"8.8.8.8", "1.1.1.1"}; t.obs.hops[0].connected_ip = "1.1.1.1"; });
    if (s == "pipeline_private_peer") return refused_clean([](Transport& t) {
        t.obs.hops[0].resolved_ips = {"10.0.0.7"}; t.obs.hops[0].dialed_ip = "10.0.0.7";
        t.obs.hops[0].connected_ip = "10.0.0.7"; });
    if (s == "pipeline_incomplete") return refused_clean([](Transport& t) { t.obs.complete = false; });
    if (s == "pipeline_status_302") return refused_clean([](Transport& t) { t.obs.http_status = 302; });
    if (s == "pipeline_hop0_url_mismatch") return refused_clean([](Transport& t) {
        t.obs.hops[0].url = redirect_url; t.obs.hops[0].resolved_ips = {"1.1.1.1"};
        t.obs.hops[0].dialed_ip = t.obs.hops[0].connected_ip = "1.1.1.1"; });
    if (s == "pipeline_redirect_loop") return refused_clean([](Transport& t) {
        AttestedHop b = t.obs.hops[0]; b.url = redirect_url; b.resolved_ips = {"1.1.1.1"};
        b.dialed_ip = b.connected_ip = "1.1.1.1";
        const AttestedHop a = t.obs.hops[0];
        t.obs.hops = {a, b, a}; });
    if (s == "pipeline_too_many_hops") return refused_clean([](Transport& t) {
        // Six distinct URLs: MaxAttestedHops is five, so even signing is refused.
        t.obs.hops.clear();
        for (int i = 0; i < 6; ++i) {
            AttestedHop h; h.url = i == 0 ? request_url : "https://h" + std::to_string(i) + ".example.net/x";
            h.resolved_ips = {"8.8.8.8"}; h.dialed_ip = h.connected_ip = "8.8.8.8";
            h.tls_chain_validated = h.tls_hostname_validated = true; t.obs.hops.push_back(h);
        } });
    if (s == "pipeline_invalid_verifier") {
        HmacAttestationVerifier weak(Bytes(8, 1));
        return refused_clean([](Transport&) {}, weak);
    }
    if (s == "pipeline_default_verifier_rejects") {
        IAttestationVerifier none;
        return refused_clean([](Transport&) {}, none);
    }
    return false;
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string s = argv[1];
    const bool ok = s.rfind("pipeline_", 0) == 0 ? pipeline(s) : primitive(s);
    std::cout << (ok ? "PASS" : "FAIL") << " connection attestation " << s << '\n';
    return ok ? 0 : 1;
}
