// Checkpoint 4/10: ConnectionAttestation primitives and the pipeline trust
// boundary. Model-free: no sockets, DNS, TLS, files, models or clocks.
// Scenario names starting "tamper_" mutate one field AFTER signing; each must
// fail verification. "pipeline_" scenarios run the real RetrievalPipeline.
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/RetrievalPipeline.h>
#include <functional>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
using Bytes = std::vector<std::uint8_t>;
const std::string request_url = "https://docs.example.org/research";
const std::string redirect_url = "https://cdn.example.net/object";

Bytes bytes_of(const std::string& s) { return Bytes(s.begin(), s.end()); }
std::string hex(const Digest& d) {
    static const char* k = "0123456789abcdef"; std::string o;
    for (auto b : d) { o += k[b >> 4]; o += k[b & 15]; }
    return o;
}
AttestationAuthority& auth() {
    static AttestationAuthority a(Bytes(32, 0x11));
    return a;
}
AttestationAuthority& other_auth() {
    static AttestationAuthority a(Bytes(32, 0x22));
    return a;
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
    if (!auth().issue(good_obs(), body_bytes, a) || !auth().verify(a)) return false;
    f(a);
    return !auth().verify(a);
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
        return auth().issue(good_obs(), body_bytes, a) && auth().verify(a) &&
               a.content_size == body_bytes.size() && equal_digest(a.content_sha256, sha256(body_bytes)) &&
               a.nonce != 0;
    }
    if (s == "short_key_fails_closed") {
        AttestationAuthority weak(Bytes(31, 1)); ConnectionAttestation a;
        a.nonce = 1;
        return !weak.valid() && !weak.issue(good_obs(), body_bytes, a) && !weak.verify(a);
    }
    if (s == "default_verifier_rejects") {
        ConnectionAttestation a; IAttestationVerifier none;
        return auth().issue(good_obs(), body_bytes, a) && !none.verify(a);
    }
    if (s == "wrong_key_rejected") {
        ConnectionAttestation a;
        return other_auth().issue(good_obs(), body_bytes, a) && !auth().verify(a);
    }
    if (s == "tamper_connected_ip") return tamper([](auto& a) { a.observed.hops[0].connected_ip = "1.1.1.1"; });
    if (s == "tamper_dialed_ip") return tamper([](auto& a) { a.observed.hops[0].dialed_ip = "1.1.1.1"; });
    if (s == "tamper_tls_chain") return tamper([](auto& a) { a.observed.hops[0].tls_chain_validated = false; });
    if (s == "tamper_tls_hostname") return tamper([](auto& a) { a.observed.hops[0].tls_hostname_validated = false; });
    if (s == "tamper_complete") return tamper([](auto& a) { a.observed.complete = false; });
    if (s == "tamper_status") return tamper([](auto& a) { a.observed.http_status = 302; });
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
        if (auth().issue(o, body_bytes, a)) return false;
        o = good_obs(); o.hops.assign(MaxAttestedHops + 1, o.hops[0]);
        if (auth().issue(o, body_bytes, a)) return false;           // too many hops
        o = good_obs(); o.hops[0].url = "https://" + std::string(3000, 'a') + ".org/";
        if (auth().issue(o, body_bytes, a)) return false;           // oversized field
        o = good_obs(); o.hops[0].resolved_ips.assign(MaxAttestedAddresses + 1, "8.8.8.8");
        if (auth().issue(o, body_bytes, a)) return false;
        return !auth().issue(good_obs(), Bytes(1024 * 1024 + 1, 'x'), a) &&
               auth().issue(good_obs(), Bytes(1024 * 1024, 'x'), a);
    }
    if (s == "nonce_unique") {
        ConnectionAttestation a, b;
        return auth().issue(good_obs(), body_bytes, a) && auth().issue(good_obs(), body_bytes, b) &&
               a.nonce != b.nonce && a.tag != b.tag;
    }
    if (s == "body_deterministic") {
        ConnectionAttestation a; Bytes x, y;
        return auth().issue(good_obs(), body_bytes, a) && encode_attestation_body(a, x) &&
               encode_attestation_body(a, y) && x == y && x.size() > 60 &&
               x[0] == 'N' && x[1] == 'A' && x[2] == 'T' && x[3] == '1';
    }
    return false;
}

// ---- pipeline tests -----------------------------------------------------
struct Transport final : IRestrictedFetcher {
    TransportObservation obs = good_obs();
    Bytes body = body_bytes;
    AttestationAuthority* signer = &auth();
    bool sign = true;
    bool cache = false; bool have = false; FetchEvidence cached;
    std::function<void(FetchEvidence&)> post;
    bool acquire(const ManifestItem&, const std::atomic<bool>&, FetchEvidence& out) override {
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
Result run(Transport& t, const IAttestationVerifier& v, unsigned times = 1) {
    Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
    RetrievalPipeline p(t, store, scan, yes, v);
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
bool refused_clean(const std::function<void(Transport&)>& f, const IAttestationVerifier& v = auth()) {
    Transport t; f(t);
    const auto r = run(t, v);
    return r.refused && !r.admitted && !r.staged;
}
bool pipeline(const std::string& s) {
    if (s == "pipeline_authentic_admitted") {
        Transport t; const auto r = run(t, auth());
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
        return run(t, auth()).admitted;
    }
    if (s == "pipeline_forged_tag") return refused_clean([](Transport& t) {
        t.post = [](FetchEvidence& e) { e.attestation.tag[0] ^= 1; }; });
    if (s == "pipeline_wrong_key") return refused_clean([](Transport& t) { t.signer = &other_auth(); });
    if (s == "pipeline_swapped_bytes") return refused_clean([](Transport& t) {
        t.post = [](FetchEvidence& e) { e.bytes = {'h', 'e', 'l', 'l', 'X'}; }; });
    if (s == "pipeline_wrong_item") return refused_clean([](Transport& t) { t.obs.item_id = 8; });
    if (s == "pipeline_wrong_manifest") return refused_clean([](Transport& t) { t.obs.manifest_id = 999; });
    if (s == "pipeline_wrong_correlation") return refused_clean([](Transport& t) { t.obs.correlation_id = 999; });
    if (s == "pipeline_replay_nonce") {
        Transport t; t.cache = true;           // same signed evidence offered twice
        Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
        RetrievalPipeline p(t, store, scan, yes, auth());
        const auto first = p.submit(manifest(), cancel).get();
        const auto second = p.submit(manifest(), cancel).get();
        return first.valid && !first.admitted.empty() && second.valid && second.admitted.empty();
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
        AttestationAuthority weak(Bytes(8, 1));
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
