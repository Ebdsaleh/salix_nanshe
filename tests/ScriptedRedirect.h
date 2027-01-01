#pragma once
// Scripted, offline redirect-revalidation harness (CP7). No DNS, sockets, TLS or files.
// Every "socket" fact below (peer address, certificate flags, status, Location) is a
// scripted VALUE. Tests prove what the contract does with simulated evidence; they do
// not prove that a real socket was pinned or a real certificate was validated.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/RedirectingStream.h>
#include <datapacket/ReplayLedger.h>
#include "TestClock.h"
#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace redirect_harness {
using namespace salix::datapacket;

inline const std::string A = "https://docs.example.org/research";
inline const std::string B = "https://cdn.example.net/object";
inline const std::string C = "https://files.example.com/blob";
inline const std::string D = "https://mirror.example.org/copy";
inline const std::string E5 = "https://edge.example.net/final";

// Host-keyed scripted resolver; call N for a host returns answers[host][min(N, size-1)].
struct HostResolver final : IResolver {
    std::map<std::string, std::vector<std::vector<std::string>>> answers;
    std::map<std::string, ResolveStatus> status;
    std::map<std::string, std::size_t> per_host;
    std::vector<std::string> asked;
    ManualClock* clock = nullptr;                // optional: a slow resolver advances time
    std::map<std::string, std::uint64_t> delay_ms;
    ResolveStatus resolve(const std::string& host, ResolverAnswer& out) override {
        asked.push_back(host);
        if (clock && delay_ms.count(host)) clock->now += delay_ms[host];
        out = ResolverAnswer{};
        const std::size_t n = per_host[host]++;
        const auto s = status.find(host);
        if (s != status.end() && s->second != ResolveStatus::Ok) return s->second;
        const auto a = answers.find(host);
        if (a == answers.end() || a->second.empty()) return ResolveStatus::NotFound;
        out.addresses = a->second[std::min(n, a->second.size() - 1)];
        return ResolveStatus::Ok;
    }
};

struct HopScript {
    std::string peer;                       // empty = the dialed address
    bool chain = true, name = true, omit_server_name = false;
    std::string server_name;                // empty = the host
    std::uint16_t status = 200;
    std::vector<std::string> locations;
    std::string mime = "text/plain";
    bool has_len = false; std::uint64_t len = 0;
    std::uint64_t delay_ms = 0;             // clock advance while "connecting"
    std::uint64_t rewind_ms = 0;            // clock regression while "connecting"
    bool refuse = false;                    // connection refused
    bool raise_cancel = false;              // sets the cancel flag during the connection
};
struct ScriptedHopTransport final : IHopTransport {
    ManualClock& clock;
    std::map<std::string, HopScript> hops;      // keyed by the URL the stream dials
    std::atomic<bool>* cancel = nullptr;
    std::vector<HopDial> dials;
    unsigned opens = 0, closes = 0, reads = 0;
    std::size_t payload = 64, served = 0;
    std::uint64_t close_delay_ms = 0;           // clock advance while a hop is closed
    explicit ScriptedHopTransport(ManualClock& c) : clock(c) {}
    bool open(const HopDial& d, HopResponse& r) override {
        ++opens; dials.push_back(d);
        const auto it = hops.find(d.url);
        if (it == hops.end() || it->second.refuse) return false;
        const HopScript& s = it->second;
        clock.now += s.delay_ms;
        clock.now -= s.rewind_ms;
        if (s.raise_cancel && cancel) cancel->store(true);
        r.peer_ip = s.peer.empty() ? d.address : s.peer;
        r.tls_chain_validated = s.chain; r.tls_hostname_validated = s.name;
        r.tls_server_name = s.omit_server_name ? "" : (s.server_name.empty() ? d.host : s.server_name);
        r.status = s.status; r.locations = s.locations; r.mime = s.mime;
        r.has_declared_length = s.has_len; r.declared_length = s.len;
        served = 0;
        return true;
    }
    StreamRead read(std::uint8_t* buf, std::size_t capacity) override {
        ++reads;
        if (served >= payload) return {StreamState::EndOfStream, 0};
        const std::size_t n = std::min(capacity, payload - served);
        for (std::size_t i = 0; i < n; ++i) buf[i] = 'x';
        served += n;
        return {StreamState::Data, n};
    }
    void close() override { ++closes; clock.now += close_delay_ms; }
};

struct Store final : IQuarantineStore {
    std::vector<std::uint8_t> copy;
    bool stage(const std::vector<std::uint8_t>& b, std::string& t) override { copy = b; t = "q"; return true; }
    bool read_immutable(const std::string&, std::vector<std::uint8_t>& o) override { o = copy; return true; }
};
struct Scan final : IContentScanner {
    ScanEvidence scan(const std::vector<std::uint8_t>&) override { return {ScanResult::Clean, "mock", "v1"}; }
};
struct Yes final : IAdmission {
    bool exact_hash_approved(std::uint64_t, const Digest&, const std::string&) override { return true; }
};
// Runs the real driver against the real stream; remembers the evidence it produced.
struct Bridge final : IRestrictedFetcher {
    BoundedFetchDriver& driver; IConnectionStream& stream;
    FetchOutcome last = FetchOutcome::InvalidArguments; FetchEvidence captured;
    Bridge(BoundedFetchDriver& d, IConnectionStream& s) : driver(d), stream(s) {}
    bool acquire(const FetchRequest& r, const std::atomic<bool>& c, FetchEvidence& out) override {
        last = driver.fetch(r, stream, c, out);
        captured = out;
        return last == FetchOutcome::Ok;
    }
};
// A fetcher that returns pre-made evidence (replay / hostile-signed chains).
struct Canned final : IRestrictedFetcher {
    FetchEvidence ev; unsigned calls = 0;
    bool acquire(const FetchRequest&, const std::atomic<bool>&, FetchEvidence& out) override {
        ++calls; out = ev; return out.attested;
    }
};

struct Walk {
    bool ok = false;
    RedirectFailure failure = RedirectFailure::None;
    PinVerdict pin = PinVerdict::Pinned;
    LocationVerdict location = LocationVerdict::Ok;
    StreamConnected info;
    std::size_t dialed = 0;
};
struct E2E { FetchOutcome fetch = FetchOutcome::InvalidArguments; bool admitted = false;
             RedirectFailure failure = RedirectFailure::None; };

struct Rig {
    ManualClock clock{1000};
    HostResolver res;
    ScriptedHopTransport tr{clock};
    std::atomic<bool> cancel{false};
    RestrictedFetchLimits limits;
    NonceLedger ledger{clock, ReplayPolicy{}};
    std::vector<std::uint8_t> key = std::vector<std::uint8_t>(32, 0x77);
    AttestationSigner signer{key, clock};
    HmacAttestationVerifier verifier{key};

    Rig() { tr.cancel = &cancel; res.clock = &clock; }
    static DataPacketManifest manifest(const std::string& url) {
        DataPacketManifest m; m.id = 101; m.correlation_id = 303;
        m.items.push_back({7, url, "text/plain", "research", 1024});
        return m;
    }
    void host(const std::string& h, const std::string& ip) { res.answers[h] = {{ip}}; }
    void redirect(const std::string& from, const std::string& to, std::uint16_t st = 302) {
        HopScript s; s.status = st; s.locations = {to}; tr.hops[from] = s;
    }
    void final(const std::string& url) { tr.hops[url] = HopScript{}; }
    // docs -> cdn (cross host); both public.
    static void two_hop(Rig& r) {
        r.host("docs.example.org", "8.8.8.8"); r.host("cdn.example.net", "1.1.1.1");
        r.host("files.example.com", "9.9.9.9"); r.host("mirror.example.org", "8.8.4.4");
        r.host("edge.example.net", "208.67.222.222");
        r.redirect(A, B); r.final(B);
    }
    Walk walk(const std::string& url = A) {
        RedirectingStream s(clock, res, tr, cancel, limits);
        const ManifestItem item{7, url, "text/plain", "research", 1024};
        Walk w;
        w.ok = s.connect(item, w.info);
        w.failure = s.failure(); w.pin = s.pin_verdict(); w.location = s.location_verdict();
        w.dialed = s.hops_dialed();
        s.close();
        return w;
    }
    E2E e2e(const std::string& url = A) {
        RedirectingStream stream(clock, res, tr, cancel, limits);
        BoundedFetchDriver driver(clock, signer, limits, 256);
        Bridge bridge(driver, stream);
        Store store; Scan scan; Yes yes;
        RetrievalPipeline p(bridge, store, scan, yes, verifier, ledger);
        const auto out = p.submit(manifest(url), cancel).get();
        E2E e; e.fetch = bridge.last; e.failure = stream.failure();
        e.admitted = out.valid && !out.admitted.empty();
        captured = bridge.captured;
        return e;
    }
    FetchEvidence captured;
    // Pipeline-only: authentic signer, caller-chosen (possibly hostile) hop chain.
    bool pipeline_with(const std::vector<AttestedHop>& hops, const std::string& url = A) {
        Canned c;
        clock.now = 1100;                           // hop timestamps in mk() are 1000..1099
        TransportObservation o;
        o.manifest_id = 101; o.correlation_id = 303; o.item_id = 7;
        o.http_status = 200; o.response_mime = "text/plain"; o.complete = true; o.hops = hops;
        c.ev.bytes = {'h', 'e', 'l', 'l', 'o'};
        c.ev.attested = signer.issue(o, c.ev.bytes, c.ev.attestation);
        if (!c.ev.attested) return false;
        return admit(c, url);
    }
    bool admit(IRestrictedFetcher& f, const std::string& url = A) {
        Store store; Scan scan; Yes yes;
        RetrievalPipeline p(f, store, scan, yes, verifier, ledger);
        const auto out = p.submit(manifest(url), cancel).get();
        return out.valid && !out.admitted.empty();
    }
};
inline AttestedHop mk(const std::string& url, const std::string& ip, std::uint64_t t,
                      std::uint16_t st = 0, const std::string& loc = "") {
    AttestedHop h; h.url = url; h.resolved_ips = {ip}; h.dialed_ip = ip; h.connected_ip = ip;
    h.tls_chain_validated = h.tls_hostname_validated = true;
    h.resolved_at_ms = t; h.dialed_at_ms = t + 1; h.redirect_status = st; h.location = loc;
    return h;
}

// ---- the registry contract: per_hop_redirect_revalidation_in_transport ----------
inline bool redirect_contract() {
    {   // honest cross-host chain is admitted by the real pipeline through the real stream
        Rig r; Rig::two_hop(r);
        const E2E e = r.e2e();
        if (!(e.admitted && r.tr.opens == 2 && r.tr.dials[1].address == "1.1.1.1")) return false;
    }
    struct Hostile { std::function<void(Rig&)> arm; unsigned max_opens; };
    const Hostile cases[] = {
        {[](Rig& r) { r.tr.hops[B].peer = "8.8.4.4"; }, 2},                                  // peer substitution on hop 2
        {[](Rig& r) { r.host("cdn.example.net", "10.0.0.7"); }, 1},                          // private re-resolution
        {[](Rig& r) { r.redirect(A, "http://cdn.example.net/object"); }, 1},                 // scheme downgrade
        {[](Rig& r) { r.redirect(B, A); }, 2},                                               // loop
        {[](Rig& r) { r.tr.hops[B].chain = false; }, 2},                                     // untrusted chain
        {[](Rig& r) { r.tr.hops[B].server_name = "docs.example.org"; }, 2},                  // certificate name
        {[](Rig& r) { r.limits.max_redirects = 0; }, 1},                                     // hop-count limit
        {[](Rig& r) { r.tr.hops[A].locations = {B, C}; }, 1},                                // ambiguous Location
    };
    for (const auto& h : cases) {
        Rig r; Rig::two_hop(r); h.arm(r);
        const E2E e = r.e2e();
        if (e.admitted || r.tr.opens > h.max_opens || r.tr.opens != r.tr.closes || r.captured.attested) return false;
    }
    {   // the pipeline independently refuses a signed chain whose hops are not linked
        Rig r; if (r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), mk(C, "9.9.9.9", 1010)})) return false;
    }
    return true;
}

// Returns 1000 until read k, then a regressed value; counts reads (EV1 check-order evidence).
struct RewindClock final : IMonotonicClock {
    unsigned k; mutable unsigned reads = 0;
    explicit RewindClock(unsigned at) : k(at) {}
    std::uint64_t now_ms() const override { ++reads; return (k && reads >= k) ? 999 : 1000; }
};

// Drives the real BoundedFetchDriver directly against a caller-built stream.
inline FetchOutcome fetch_direct(Rig& r, BoundedFetchDriver& driver, IConnectionStream& stream, FetchEvidence& ev,
                                 const std::string& url = A) {
    const ManifestItem item{7, url, "text/plain", "research", 1024};
    const FetchRequest req{101, 303, item};
    return driver.fetch(req, stream, r.cancel, ev);
}

// A clock that raises the cancel flag when it is read for the k-th time and remembers how
// many connections had been opened at that moment (scripted cancellation race).
struct RaceClock final : IMonotonicClock {
    const ManualClock& base; std::atomic<bool>& flag; const ScriptedHopTransport& tr;
    unsigned cancel_at; mutable unsigned reads = 0; mutable int opens_when_set = -1;
    RaceClock(const ManualClock& b, std::atomic<bool>& f, const ScriptedHopTransport& t, unsigned k)
        : base(b), flag(f), tr(t), cancel_at(k) {}
    std::uint64_t now_ms() const override {
        if (++reads == cancel_at) { opens_when_set = static_cast<int>(tr.opens); flag.store(true); }
        return base.now;
    }
};
// CP8-R1: a clock that jumps forward by `jump` ms on the k-th read after the n-th resolver call, and records
// how old the DNS resolution is on the last clock read before each transport open. The jump position is
// expressed relative to the resolution, so a test can aim it at the read that authorises a dial without
// depending on how many other reads the walker makes.
struct JumpClock final : IMonotonicClock {
    ManualClock& base; const HostResolver& res;
    unsigned hop_n, at_read; std::uint64_t jump;
    mutable std::size_t seen_asks = 0; mutable unsigned reads_since = 0;
    mutable std::uint64_t last = 0; mutable std::vector<std::uint64_t> resolved_at;
    JumpClock(ManualClock& b, const HostResolver& r, unsigned n, unsigned k, std::uint64_t j)
        : base(b), res(r), hop_n(n), at_read(k), jump(j) {}
    std::uint64_t now_ms() const override {
        if (res.asked.size() > seen_asks) { seen_asks = res.asked.size(); resolved_at.push_back(last); reads_since = 0; }
        ++reads_since;
        if (seen_asks == hop_n && reads_since == at_read) base.now += jump;
        last = base.now;
        return last;
    }
};
// Records, for each open, the age of the DNS resolution at the last clock read before that open, and the
// number of clock reads since the resolution (so a clean run reveals which read authorises the dial).
struct AgeProbe final : IHopTransport {
    ScriptedHopTransport& in; const JumpClock& jc;
    std::vector<std::uint64_t> age_at_open; std::vector<unsigned> reads_at_open;
    AgeProbe(ScriptedHopTransport& t, const JumpClock& c) : in(t), jc(c) {}
    bool open(const HopDial& d, HopResponse& r) override {
        age_at_open.push_back(jc.last - jc.resolved_at.back()); reads_at_open.push_back(jc.reads_since);
        return in.open(d, r);
    }
    StreamRead read(std::uint8_t* b, std::size_t n) override { return in.read(b, n); }
    void close() override { in.close(); }
};

// Walks with the cancel flag raised at clock read k. True when no connection was opened
// after the flag was set (the property the dial gate must guarantee).
inline bool no_dial_after_cancel(unsigned k, unsigned& total_reads, bool& flag_was_set) {
    Rig r; Rig::two_hop(r);
    RaceClock rc(r.clock, r.cancel, r.tr, k);
    RedirectingStream s(rc, r.res, r.tr, r.cancel, r.limits);
    StreamConnected info;
    const ManifestItem item{7, A, "text/plain", "research", 1024};
    s.connect(item, info);
    s.close();
    total_reads = rc.reads; flag_was_set = rc.opens_when_set >= 0;
    return !flag_was_set || static_cast<int>(r.tr.opens) == rc.opens_when_set;
}

// CP8 adapter-boundary contract: limits authority, observation bounds, cancel gate.
inline bool adapter_boundary_contract() {
    {   // a walker allowed more than the driver is refused before any resolve or dial
        Rig r; Rig::two_hop(r);
        RestrictedFetchLimits walker; walker.total_timeout_ms = 60000;           // driver keeps the 30 s default
        RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker);
        BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
        FetchEvidence ev;
        if (fetch_direct(r, driver, stream, ev) != FetchOutcome::LimitsMismatch ||
            r.tr.opens != 0 || !r.res.asked.empty() || ev.attested) return false;
    }
    {   // invalid limits are refused by the walker itself, before any resolve or dial
        Rig r; Rig::two_hop(r); r.limits.connect_timeout_ms = 0;
        const Walk w = r.walk();
        if (w.ok || w.failure != RedirectFailure::InvalidLimits || r.tr.opens != 0 || !r.res.asked.empty()) return false;
    }
    {   // malformed observation metadata is refused before it can be compared or signed
        Rig r; Rig::two_hop(r); r.tr.hops[B].mime = "text/plain\r\nX: y";
        const E2E e = r.e2e();
        if (e.admitted || r.captured.attested || r.tr.opens != r.tr.closes) return false;
    }
    {   // cancellation raised at every clock read never leads to a dial after the signal
        unsigned reads = 0; bool set = false;
        no_dial_after_cancel(0, reads, set);
        for (unsigned k = 1; k <= reads + 1; ++k) { unsigned t; bool s; if (!no_dial_after_cancel(k, t, s)) return false; }
    }
    return true;
}
} // namespace redirect_harness
