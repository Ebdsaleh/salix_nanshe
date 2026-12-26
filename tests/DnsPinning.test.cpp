// Checkpoint 6: offline DNS resolution and IP-pinning contract. Scripted resolvers
// and transports only: no DNS, sockets, TLS or real clocks.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/DnsPinning.h>
#include <datapacket/RetrievalPipeline.h>
#include "ScriptedPinning.h"
#include <atomic>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
const std::string url_a = "https://docs.example.org/research";
const std::string url_b = "https://cdn.example.net/object";
using Answers = std::vector<std::string>;
constexpr std::uint64_t t0 = 1000000;

PinVerdict pin_once(const Answers& answers, AddressPin* keep = nullptr, const std::string& url = url_a) {
    ManualClock c(t0); ScriptedResolver r; r.script = {answers};
    AddressPinner p(c, r); AddressPin pin;
    const auto v = p.pin(url, pin);
    if (keep) *keep = pin;
    return v;
}

bool resolver_scenarios(const std::string& s) {
    if (s == "pin_selects_first_answer") {
        AddressPin pin;
        return pin_once({"8.8.8.8", "8.8.4.4", "1.1.1.1"}, &pin) == PinVerdict::Pinned &&
               pin.address() == "8.8.8.8" && pin.answers().size() == 3 &&
               pin.host() == "docs.example.org" && pin.resolved_at_ms() == t0 && pin.valid();
    }
    if (s == "pin_single_answer") return pin_once({"8.8.8.8"}) == PinVerdict::Pinned;
    if (s == "pin_mixed_public_private_rejected")   // public answer FIRST must not rescue the set
        return pin_once({"8.8.8.8", "10.0.0.7"}) == PinVerdict::DisallowedAddress &&
               pin_once({"10.0.0.7", "8.8.8.8"}) == PinVerdict::DisallowedAddress;
    if (s == "pin_private_ranges_rejected") {
        for (const char* ip : {"10.0.0.1", "172.16.0.1", "192.168.1.1", "127.0.0.1",
                               "169.254.169.254", "100.64.0.1", "0.0.0.0", "224.0.0.1",
                               "255.255.255.255", "192.0.2.1"})
            if (pin_once({ip}) != PinVerdict::DisallowedAddress) return false;
        return true;
    }
    if (s == "pin_ipv6_and_malformed_rejected") {
        for (const char* ip : {"::1", "2001:4860:4860::8888", "8.8.8", "8.8.8.8.8", "256.1.1.1",
                               "08.8.8.8", "8.8.8.8 ", "", " 8.8.8.8", "dns.example.org"})
            if (pin_once({ip}) != PinVerdict::DisallowedAddress) return false;
        return true;
    }
    if (s == "pin_empty_answer_rejected") return pin_once({}) == PinVerdict::NoAnswers;
    if (s == "pin_too_many_answers") {
        Answers nine, eight;
        for (int i = 1; i <= 9; ++i) nine.push_back("8.8.8." + std::to_string(i));
        eight.assign(nine.begin(), nine.begin() + 8);
        return pin_once(nine) == PinVerdict::TooManyAnswers && pin_once(eight) == PinVerdict::Pinned;
    }
    if (s == "pin_duplicate_answers_rejected")
        return pin_once({"8.8.8.8", "8.8.4.4", "8.8.8.8"}) == PinVerdict::DuplicateAddress;
    if (s == "pin_default_resolver_fails_closed") {
        ManualClock c(t0); IResolver none; AddressPinner p(c, none); AddressPin pin;
        return p.pin(url_a, pin) == PinVerdict::ResolverFailed && !pin.valid();
    }
    if (s == "pin_not_found_and_failure") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        r.status = ResolveStatus::NotFound;
        const bool a = p.pin(url_a, pin) == PinVerdict::NotFound && !pin.valid();
        r.status = ResolveStatus::Failed;
        return a && p.pin(url_a, pin) == PinVerdict::ResolverFailed && !pin.valid();
    }
    if (s == "pin_invalid_url_never_resolves") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        for (const char* u : {"http://docs.example.org/", "https://8.8.8.8/", "https://user@docs.example.org/",
                              "ftp://x/", "", "https://[::1]/", "docs.example.org"})
            if (p.pin(u, pin) != PinVerdict::InvalidUrl || pin.valid()) return false;
        return r.calls == 0;
    }
    if (s == "pin_invalid_policy") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}}; AddressPin pin;
        PinPolicy zero; zero.max_age_ms = 0;
        PinPolicy big; big.max_age_ms = MaxResolutionAgeMs + 1;
        AddressPinner a(c, r, zero), b(c, r, big);
        return a.pin(url_a, pin) == PinVerdict::InvalidPolicy &&
               b.pin(url_a, pin) == PinVerdict::InvalidPolicy && r.calls == 0;
    }
    if (s == "pin_clock_regression") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        c.now = t0 - 1;
        return p.pin(url_a, pin) == PinVerdict::ClockFault && !pin.valid();
    }
    if (s == "revalidate_unchanged") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8", "8.8.4.4"}};
        AddressPinner p(c, r); AddressPin pin;
        return p.pin(url_a, pin) == PinVerdict::Pinned && p.revalidate(pin) == PinVerdict::Pinned;
    }
    if (s == "revalidate_rebind_to_private") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}, {"10.0.0.7"}};
        AddressPinner p(c, r); AddressPin pin;
        return p.pin(url_a, pin) == PinVerdict::Pinned &&
               p.revalidate(pin) == PinVerdict::DisallowedAddress;
    }
    if (s == "revalidate_changed_public_requires_repin") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}, {"1.1.1.1"}};
        AddressPinner p(c, r); AddressPin pin;
        return p.pin(url_a, pin) == PinVerdict::Pinned &&
               p.revalidate(pin) == PinVerdict::Changed && pin.address() == "8.8.8.8";
    }
    if (s == "revalidate_reordered_or_extended_is_changed") {
        ManualClock c(t0); ScriptedResolver r;
        r.script = {{"8.8.8.8", "8.8.4.4"}, {"8.8.4.4", "8.8.8.8"}, {"8.8.8.8", "8.8.4.4", "1.1.1.1"}};
        AddressPinner p(c, r); AddressPin pin;
        return p.pin(url_a, pin) == PinVerdict::Pinned &&
               p.revalidate(pin) == PinVerdict::Changed && p.revalidate(pin) == PinVerdict::Changed;
    }
    if (s == "revalidate_resolver_failure_and_invalid_pin") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        r.status = ResolveStatus::Failed;
        const bool a = p.revalidate(pin) == PinVerdict::ResolverFailed;
        return a && p.revalidate(AddressPin{}) == PinVerdict::NoAnswers;
    }
    if (s == "fresh_boundary_and_stale") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        c.now = t0 + MaxResolutionAgeMs;
        const bool edge = p.check_fresh(pin) == PinVerdict::Pinned;
        c.now = t0 + MaxResolutionAgeMs + 1;
        return edge && p.check_fresh(pin) == PinVerdict::Stale;
    }
    if (s == "fresh_policy_stricter_than_maximum") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        PinPolicy tight; tight.max_age_ms = 100;
        AddressPinner p(c, r, tight); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        c.now = t0 + 101;
        return p.check_fresh(pin) == PinVerdict::Stale;
    }
    if (s == "fresh_clock_regression_and_invalid_pin") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8"}};
        AddressPinner p(c, r); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        c.now = t0 - 5;
        return p.check_fresh(pin) == PinVerdict::ClockFault &&
               p.check_fresh(AddressPin{}) == PinVerdict::InvalidPolicy;
    }
    if (s == "fresh_at_is_pure_and_judges_the_supplied_timestamp") {
        // CP8-R1: check_fresh_at never samples the clock; it decides on the timestamp it is given (inclusive bound).
        struct CountingClock final : IMonotonicClock {
            mutable unsigned reads = 0; std::uint64_t now = 0;
            std::uint64_t now_ms() const override { ++reads; return now; }
        };
        CountingClock c; c.now = t0; ScriptedResolver r; r.script = {{"8.8.8.8"}};
        PinPolicy tight; tight.max_age_ms = 100;
        AddressPinner p(c, r, tight); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        const unsigned before = c.reads;
        c.now = t0 + 100000;                                        // the clock says "very late" ...
        const bool at_edge = p.check_fresh_at(pin, t0 + 100) == PinVerdict::Pinned;   // ... the supplied stamp decides
        const bool over = p.check_fresh_at(pin, t0 + 101) == PinVerdict::Stale;
        const bool back = p.check_fresh_at(pin, t0 - 1) == PinVerdict::ClockFault;
        const bool invalid = p.check_fresh_at(AddressPin{}, t0) == PinVerdict::InvalidPolicy;
        return at_edge && over && back && invalid && c.reads == before;
    }
    if (s == "peer_must_equal_pin") {
        ManualClock c(t0); ScriptedResolver r; r.script = {{"8.8.8.8", "8.8.4.4"}};
        AddressPinner p(c, r); AddressPin pin;
        if (p.pin(url_a, pin) != PinVerdict::Pinned) return false;
        return p.check_peer(pin, "8.8.8.8") == PinVerdict::Pinned &&
               p.check_peer(pin, "8.8.4.4") == PinVerdict::PeerMismatch &&   // another answer is not the pin
               p.check_peer(pin, "10.0.0.7") == PinVerdict::PeerMismatch &&
               p.check_peer(pin, "") == PinVerdict::PeerMismatch &&
               p.check_peer(AddressPin{}, "8.8.8.8") == PinVerdict::PeerMismatch;
    }
    if (s == "validate_answers_is_pure_policy")
        return validate_answers({"8.8.8.8"}) == PinVerdict::Pinned &&
               validate_answers({}) == PinVerdict::NoAnswers &&
               validate_answers({"10.0.0.1"}) == PinVerdict::DisallowedAddress;
    return false;
}

// ---- pipeline scenarios: the pipeline re-applies the pin contract itself ----------
struct Store final : IQuarantineStore {
    bool staged = false; std::vector<std::uint8_t> copy;
    bool stage(const std::vector<std::uint8_t>& b, std::string& t) override { staged = true; copy = b; t = "q"; return true; }
    bool read_immutable(const std::string&, std::vector<std::uint8_t>& o) override { o = copy; return true; }
};
struct Scan final : IContentScanner {
    ScanEvidence scan(const std::vector<std::uint8_t>&) override { return {ScanResult::Clean, "mock", "v1"}; }
};
struct Yes final : IAdmission {
    bool exact_hash_approved(std::uint64_t, const Digest&, const std::string&) override { return true; }
};
DataPacketManifest manifest() {
    DataPacketManifest m; m.id = 101; m.correlation_id = 303;
    m.items.push_back({7, url_a, "text/plain", "research", 1024});
    return m;
}
ManualClock pclock(t0 + 500);
AttestationSigner& signer() {
    static AttestationSigner s(std::vector<std::uint8_t>(32, 0x66), pclock);
    return s;
}
const HmacAttestationVerifier& verifier() {
    static HmacAttestationVerifier v(std::vector<std::uint8_t>(32, 0x66));
    return v;
}
struct HopSpec {
    std::string url = url_a; Answers answers{"8.8.8.8"}; std::string dialed = "8.8.8.8", connected = "8.8.8.8";
    std::uint64_t resolved = t0 + 100, dialed_at = t0 + 105;
};
struct Hand final : IRestrictedFetcher {
    std::vector<HopSpec> hops{HopSpec{}};
    bool acquire(const FetchRequest& request, const std::atomic<bool>&, FetchEvidence& out) override {
        out = FetchEvidence{};
        TransportObservation o;
        o.manifest_id = request.manifest_id; o.correlation_id = request.correlation_id;
        o.item_id = request.item.id; o.http_status = 200; o.response_mime = "text/plain"; o.complete = true;
        for (std::size_t i = 0; i < hops.size(); ++i) {
            const auto& h = hops[i];
            AttestedHop a; a.url = h.url;
            if (i + 1 < hops.size()) { a.redirect_status = 302; a.location = hops[i + 1].url; }  // CP7 linkage
            a.resolved_ips = h.answers; a.dialed_ip = h.dialed;
            a.connected_ip = h.connected; a.tls_chain_validated = a.tls_hostname_validated = true;
            a.resolved_at_ms = h.resolved; a.dialed_at_ms = h.dialed_at;
            o.hops.push_back(a);
        }
        out.bytes = {'h', 'e', 'l', 'l', 'o'};
        out.attested = signer().issue(o, out.bytes, out.attestation);
        return out.attested;
    }
};
bool admitted(Hand& f, std::uint64_t issue_at = t0 + 500) {
    pclock.now = issue_at;
    Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
    NonceLedger ledger(pclock, ReplayPolicy{});
    RetrievalPipeline p(f, store, scan, yes, verifier(), ledger);
    const auto out = p.submit(manifest(), cancel).get();
    const bool ok = out.valid && !out.admitted.empty();
    if (!ok && store.staged) return true;       // refusal must never reach quarantine; flag by returning "admitted"
    return ok;
}
bool refused(Hand& f, std::uint64_t issue_at = t0 + 500) { return !admitted(f, issue_at); }

bool pipeline_scenarios(const std::string& s) {
    Hand f;
    if (s == "pipeline_pinned_admitted") return admitted(f);
    if (s == "pipeline_dialed_not_first_answer") {
        f.hops[0].answers = {"8.8.8.8", "8.8.4.4"}; f.hops[0].dialed = f.hops[0].connected = "8.8.4.4";
        return refused(f);
    }
    if (s == "pipeline_first_of_many_admitted") {
        f.hops[0].answers = {"8.8.8.8", "8.8.4.4"};
        return admitted(f);
    }
    if (s == "pipeline_mixed_answers_refused") {
        f.hops[0].answers = {"8.8.8.8", "10.0.0.7"};
        return refused(f);
    }
    if (s == "pipeline_duplicate_answers_refused") {
        f.hops[0].answers = {"8.8.8.8", "8.8.8.8"};
        return refused(f);
    }
    if (s == "pipeline_too_many_answers_refused") {
        f.hops[0].answers.clear();
        for (int i = 1; i <= 9; ++i) f.hops[0].answers.push_back("8.8.8." + std::to_string(i));
        f.hops[0].dialed = f.hops[0].connected = "8.8.8.1";
        return refused(f);
    }
    if (s == "pipeline_peer_differs_from_pin_refused") {
        f.hops[0].connected = "1.1.1.1";
        return refused(f);
    }
    if (s == "pipeline_peer_private_refused") {
        f.hops[0].connected = "10.0.0.7";
        return refused(f);
    }
    if (s == "pipeline_resolution_age_boundary") {
        f.hops[0].resolved = t0 + 100; f.hops[0].dialed_at = t0 + 100 + MaxResolutionAgeMs;
        return admitted(f, t0 + 20000);
    }
    if (s == "pipeline_stale_resolution_refused") {
        f.hops[0].resolved = t0 + 100; f.hops[0].dialed_at = t0 + 100 + MaxResolutionAgeMs + 1;
        return refused(f, t0 + 20000);
    }
    if (s == "pipeline_dialed_before_resolved_refused") {
        f.hops[0].resolved = t0 + 200; f.hops[0].dialed_at = t0 + 199;
        return refused(f);
    }
    if (s == "pipeline_dialed_after_issue_refused") {
        f.hops[0].dialed_at = t0 + 501;           // attestation issued at t0 + 500
        return refused(f);
    }
    if (s == "pipeline_missing_timestamps_refused") {
        f.hops[0].resolved = 0; f.hops[0].dialed_at = 0;     // unfilled evidence, large clock
        return refused(f);
    }
    if (s == "pipeline_dial_long_before_issue_refused") {
        f.hops[0].dialed_at = t0 + 105; f.hops[0].resolved = t0 + 100;
        return refused(f, t0 + 105 + MaxDialToIssueMs + 1) && admitted(f, t0 + 105 + MaxDialToIssueMs);
    }
    if (s == "pipeline_redirect_fresh_resolution_admitted") {
        f.hops = {HopSpec{}, HopSpec{url_b, {"1.1.1.1"}, "1.1.1.1", "1.1.1.1", t0 + 110, t0 + 112}};
        return admitted(f);
    }
    if (s == "pipeline_redirect_reuses_resolution_refused") {
        f.hops = {HopSpec{}, HopSpec{url_b, {"1.1.1.1"}, "1.1.1.1", "1.1.1.1", t0 + 100, t0 + 112}};
        return refused(f);                       // hop 2 resolved before hop 1 dialed
    }
    if (s == "pipeline_redirect_rebind_to_private_refused") {
        f.hops = {HopSpec{}, HopSpec{url_b, {"1.1.1.1", "10.0.0.7"}, "1.1.1.1", "1.1.1.1", t0 + 110, t0 + 112}};
        return refused(f);
    }
    return false;
}

// ---- end-to-end: scripted pinning transport -> driver -> real pipeline -------------
struct Outcome { FetchOutcome fetch = FetchOutcome::InvalidArguments; bool admitted = false; };
struct Bridge final : IRestrictedFetcher {
    BoundedFetchDriver& driver; PinningStream& stream; FetchOutcome last = FetchOutcome::InvalidArguments;
    Bridge(BoundedFetchDriver& d, PinningStream& s) : driver(d), stream(s) {}
    bool acquire(const FetchRequest& r, const std::atomic<bool>& c, FetchEvidence& out) override {
        last = driver.fetch(r, stream, c, out);
        return last == FetchOutcome::Ok;
    }
};
Outcome e2e(PinningStream& stream, ManualClock& clock) {
    AttestationSigner sgn(std::vector<std::uint8_t>(32, 0x44), clock);
    HmacAttestationVerifier ver(std::vector<std::uint8_t>(32, 0x44));
    BoundedFetchDriver driver(clock, sgn, {}, 256);
    Bridge bridge(driver, stream);
    Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
    NonceLedger ledger(clock, ReplayPolicy{});
    RetrievalPipeline p(bridge, store, scan, yes, ver, ledger);
    const auto out = p.submit(manifest(), cancel).get();
    return {bridge.last, out.valid && !out.admitted.empty()};
}
bool e2e_scenarios(const std::string& s) {
    ManualClock clock(t0); ScriptedResolver res;
    if (s == "e2e_pinned_transport_admitted") {
        res.script = {{"8.8.8.8", "8.8.4.4"}};
        PinningStream st(clock, res, {url_a});
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::Ok && o.admitted && res.calls == 1;
    }
    if (s == "e2e_rebinding_resolver_cannot_redirect_dial") {
        res.script = {{"8.8.8.8"}, {"10.0.0.7"}};       // second query would rebind to private
        PinningStream st(clock, res, {url_a});
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::Ok && o.admitted && res.calls == 1;   // resolved once, dialed the pin
    }
    if (s == "e2e_naive_reresolve_refused") {
        res.script = {{"8.8.8.8"}, {"10.0.0.7"}};
        PinningStream st(clock, res, {url_a});
        st.naive_reresolve = true;
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::Ok && !o.admitted && res.calls == 2;  // pipeline refuses the private dial
    }
    if (s == "e2e_peer_mismatch_stops_transport") {
        res.script = {{"8.8.8.8"}};
        PinningStream st(clock, res, {url_a});
        st.peer_override = "1.1.1.1";
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::ConnectFailed && !o.admitted;
    }
    if (s == "e2e_naive_peer_mismatch_refused") {
        res.script = {{"8.8.8.8"}};
        PinningStream st(clock, res, {url_a});
        st.naive_reresolve = true; st.peer_override = "1.1.1.1";    // adapter does not enforce the pin
        const auto o = e2e(st, clock);
        return !o.admitted;                                          // pipeline still refuses dialed != connected
    }
    if (s == "e2e_stale_pin_stops_transport") {
        res.script = {{"8.8.8.8"}};
        PinningStream st(clock, res, {url_a});
        st.dial_delay_ms = MaxResolutionAgeMs + 1;
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::ConnectFailed && !o.admitted;
    }
    if (s == "e2e_default_resolver_fails_closed") {
        IResolver none; ScriptedResolver unused;
        struct NoResolve final : IConnectionStream {
            ManualClock& c; IResolver& r;
            NoResolve(ManualClock& x, IResolver& y) : c(x), r(y) {}
            bool connect(const ManifestItem&, StreamConnected&) override {
                AddressPinner p(c, r); AddressPin pin;
                return p.pin(url_a, pin) == PinVerdict::Pinned;
            }
        } st(clock, none);
        AttestationSigner sgn(std::vector<std::uint8_t>(32, 0x44), clock);
        BoundedFetchDriver driver(clock, sgn, {}, 256);
        FetchEvidence ev; std::atomic<bool> cancel{false};
        const ManifestItem item = manifest().items[0];
        return driver.fetch(FetchRequest{101, 303, item}, st, cancel, ev) == FetchOutcome::ConnectFailed &&
               ev.bytes.empty() && !ev.attested;
    }
    if (s == "e2e_each_redirect_hop_resolves_again") {
        res.script = {{"8.8.8.8"}, {"1.1.1.1"}};
        PinningStream st(clock, res, {url_a, url_b});
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::Ok && o.admitted && res.calls == 2;
    }
    if (s == "e2e_reused_resolution_across_hops_refused") {
        res.script = {{"8.8.8.8"}, {"1.1.1.1"}};
        PinningStream st(clock, res, {url_a, url_b});
        st.reuse_resolution = true;                  // hostile adapter reports the old resolution time
        st.dial_delay_ms = 5;                        // millisecond granularity: equal times are not provably reuse
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::Ok && !o.admitted;
    }
    if (s == "e2e_redirect_hop_resolves_private_stops") {
        res.script = {{"8.8.8.8"}, {"10.0.0.7"}};
        PinningStream st(clock, res, {url_a, url_b});
        const auto o = e2e(st, clock);
        return o.fetch == FetchOutcome::ConnectFailed && !o.admitted;
    }
    return false;
}
bool run(const std::string& s) {
    if (s.rfind("pipeline_", 0) == 0) return pipeline_scenarios(s);
    if (s.rfind("e2e_", 0) == 0) return e2e_scenarios(s);
    return resolver_scenarios(s);
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const bool ok = run(argv[1]);
    std::cout << (ok ? "PASS" : "FAIL") << " dns pinning " << argv[1] << '\n';
    return ok ? 0 : 1;
}
