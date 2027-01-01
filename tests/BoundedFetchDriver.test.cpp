// Checkpoint 5 Phase B: BoundedFetchDriver. Scripted streams only: no sockets,
// DNS, TLS, files or real clocks. Time advances only when a script says so.
#include <datapacket/BoundedFetchDriver.h>
#include "TestClock.h"
#include <algorithm>
#include <atomic>
#include <functional>
#include <iostream>
#include <string>
#include <vector>
using namespace salix::datapacket;
namespace {
const std::string url = "https://docs.example.org/research";
constexpr std::size_t cap = 1024;
ManualClock clk(1000);
AttestationSigner& signer() {
    static AttestationSigner s(std::vector<std::uint8_t>(32, 0x33), clk);
    return s;
}
const HmacAttestationVerifier& verifier() {
    static HmacAttestationVerifier v(std::vector<std::uint8_t>(32, 0x33));
    return v;
}
AttestedHop good_hop() {
    AttestedHop h; h.url = url; h.resolved_ips = {"8.8.8.8"};
    h.dialed_ip = "8.8.8.8"; h.connected_ip = "8.8.8.8";
    h.tls_chain_validated = true; h.tls_hostname_validated = true;
    return h;
}
ManifestItem item() { return {7, url, "text/plain", "research", static_cast<std::uint32_t>(cap)}; }

struct Stream final : IConnectionStream {
    // script
    std::size_t available = 100;
    bool connect_ok = true, fail_after_available = false, declared = false;
    std::uint64_t declared_length = 0;
    std::vector<AttestedHop> hops{good_hop()};
    std::uint64_t connect_advance_ms = 0, read_advance_ms = 0;
    std::int64_t regress_on_read = -1;           // read index at which the clock jumps back
    std::size_t cancel_after_reads = 0;
    std::atomic<bool>* cancel = nullptr;
    bool overrun = false, zero_data = false;
    // observations
    std::size_t served = 0, reads = 0, reads_after_signal = 0, closes = 0, max_request = 0;
    bool connect(const ManifestItem&, StreamConnected& info) override {
        clk.now += connect_advance_ms;
        if (!connect_ok) return false;
        info.hops = hops; info.http_status = 200; info.response_mime = "text/plain";
        info.has_declared_length = declared; info.declared_length = declared_length;
        return true;
    }
    StreamRead read(std::uint8_t* buf, std::size_t capacity) override {
        const std::size_t index = reads++;
        max_request = std::max(max_request, capacity);
        if (cancel && cancel->load()) ++reads_after_signal;
        if (regress_on_read >= 0 && static_cast<std::int64_t>(index) == regress_on_read)
            clk.now -= 1;
        clk.now += read_advance_ms;
        if (zero_data) return {StreamState::Data, 0};
        if (overrun) return {StreamState::Data, capacity + 1};
        if (served >= available) {
            if (fail_after_available) return {StreamState::Failed, 0};
            return {StreamState::EndOfStream, 0};
        }
        const std::size_t n = std::min(capacity, available - served);
        for (std::size_t i = 0; i < n; ++i) buf[i] = static_cast<std::uint8_t>('a' + (served + i) % 26);
        served += n;
        if (cancel && cancel_after_reads != 0 && reads == cancel_after_reads) cancel->store(true);
        return {StreamState::Data, n};
    }
    void close() override { ++closes; }
};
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
// Adapter: the real pipeline calls a fetcher that delegates to the driver.
struct DriverFetcher final : IRestrictedFetcher {
    BoundedFetchDriver& driver; Stream& stream; FetchOutcome last = FetchOutcome::InvalidArguments;
    std::uint64_t seen_manifest = 0, seen_correlation = 0;
    DriverFetcher(BoundedFetchDriver& d, Stream& s) : driver(d), stream(s) {}
    bool acquire(const FetchRequest& request, const std::atomic<bool>& c, FetchEvidence& out) override {
        seen_manifest = request.manifest_id; seen_correlation = request.correlation_id;
        last = driver.fetch(request, stream, c, out);
        return last == FetchOutcome::Ok;
    }
};
DataPacketManifest manifest() {
    DataPacketManifest m; m.id = 101; m.correlation_id = 303; m.items.push_back(item()); return m;
}
struct Admit { bool admitted = false, staged = false; };
Admit through_pipeline(DriverFetcher& f, NonceLedger& ledger, unsigned times = 1) {
    Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
    RetrievalPipeline p(f, store, scan, yes, verifier(), ledger);
    Admit a;
    for (unsigned i = 0; i < times; ++i) {
        const auto out = p.submit(manifest(), cancel).get();
        a.admitted = out.valid && !out.admitted.empty();
    }
    a.staged = store.staged;
    return a;
}
bool nothing(const FetchEvidence& e) { return e.bytes.empty() && !e.attested && e.attestation.nonce == 0; }

struct Fixture {
    ManifestItem it = item(); std::uint64_t manifest_id = 101, correlation_id = 303;
    std::atomic<bool> cancel{false};
    FetchEvidence ev; Stream st;
    FetchOutcome go(RestrictedFetchLimits l = {}, std::size_t chunk = 256) {
        clk.now = 1000;
        BoundedFetchDriver d(clk, signer(), l, chunk);
        return d.fetch(FetchRequest{manifest_id, correlation_id, it}, st, cancel, ev);
    }
};

bool run(const std::string& s) {
    Fixture f;
    if (s == "happy_path_admitted_by_real_pipeline") {
        clk.now = 1000;
        f.st.available = 700;
        BoundedFetchDriver d(clk, signer(), {}, 256);
        DriverFetcher fetcher(d, f.st);
        NonceLedger ledger(clk, ReplayPolicy{});
        const auto a = through_pipeline(fetcher, ledger);
        return fetcher.last == FetchOutcome::Ok && a.admitted && a.staged && f.st.closes == 1;
    }
    if (s == "pipeline_supplies_request_context") {
        clk.now = 1000; f.st.available = 64;
        BoundedFetchDriver d(clk, signer(), {}, 256);
        DriverFetcher fetcher(d, f.st);
        NonceLedger ledger(clk, ReplayPolicy{});
        const auto a = through_pipeline(fetcher, ledger);
        // IDs reach the fetcher from the manifest and are bound into the attestation
        return a.admitted && fetcher.seen_manifest == 101 && fetcher.seen_correlation == 303;
    }
    if (s == "wrong_request_ids_refused_by_pipeline") {
        // A driver told the wrong IDs signs them truthfully; the pipeline must refuse.
        f.manifest_id = 999; f.st.available = 64;
        if (f.go() != FetchOutcome::Ok) return false;
        struct Fixed final : IRestrictedFetcher {
            FetchEvidence saved;
            bool acquire(const FetchRequest&, const std::atomic<bool>&, FetchEvidence& o) override { o = saved; return true; }
        } fixed; fixed.saved = f.ev;
        Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
        NonceLedger ledger(clk, ReplayPolicy{});
        RetrievalPipeline p(fixed, store, scan, yes, verifier(), ledger);
        const auto out = p.submit(manifest(), cancel).get();
        return out.admitted.empty() && !store.staged;
    }
    if (s == "exact_cap_ok") {
        f.st.available = cap;
        return f.go() == FetchOutcome::Ok && f.ev.bytes.size() == cap && f.ev.attested;
    }
    if (s == "cap_plus_one_oversized") {
        f.st.available = cap + 1;
        return f.go() == FetchOutcome::Oversized && nothing(f.ev);
    }
    if (s == "oversized_never_buffered") {
        f.st.available = cap * 64;
        const auto r = f.go({}, 512);
        // Stream was never asked for more than chunk size, and only cap+1 bytes
        // could ever be requested in total.
        return r == FetchOutcome::Oversized && nothing(f.ev) && f.st.max_request <= 512 &&
               f.st.served <= cap + 512;
    }
    if (s == "declared_length_over_cap") {
        f.st.declared = true; f.st.declared_length = cap + 1; f.st.available = 10;
        return f.go() == FetchOutcome::Oversized && nothing(f.ev) && f.st.reads == 0;
    }
    if (s == "declared_length_short") {          // body shorter than Content-Length
        f.st.declared = true; f.st.declared_length = 500; f.st.available = 100;
        return f.go() == FetchOutcome::Incomplete && nothing(f.ev);
    }
    if (s == "declared_length_long") {           // body longer than Content-Length
        f.st.declared = true; f.st.declared_length = 100; f.st.available = 200;
        return f.go() == FetchOutcome::Incomplete && nothing(f.ev);
    }
    if (s == "empty_body_incomplete") {
        f.st.available = 0;
        return f.go() == FetchOutcome::Incomplete && nothing(f.ev);
    }
    if (s == "mid_stream_failure") {
        f.st.available = 300; f.st.fail_after_available = true;
        return f.go() == FetchOutcome::StreamFailed && nothing(f.ev);
    }
    if (s == "connect_failure") {
        f.st.connect_ok = false;
        return f.go() == FetchOutcome::ConnectFailed && nothing(f.ev) && f.st.reads == 0 &&
               f.st.closes == 1;
    }
    if (s == "default_stream_fails_closed") {
        IConnectionStream base; clk.now = 1000;
        BoundedFetchDriver d(clk, signer(), {}, 256);
        FetchEvidence ev; std::atomic<bool> c{false};
        const ManifestItem it = item();
        return d.fetch(FetchRequest{101, 303, it}, base, c, ev) == FetchOutcome::ConnectFailed &&
               nothing(ev);
    }
    if (s == "connect_timeout") {
        f.st.connect_advance_ms = 10001;
        return f.go() == FetchOutcome::TimedOut && nothing(f.ev) && f.st.reads == 0;
    }
    if (s == "total_timeout_mid_stream") {
        f.st.available = 1000; f.st.read_advance_ms = 15000;   // 2nd read lands past 30 s
        return f.go({}, 100) == FetchOutcome::TimedOut && nothing(f.ev) && f.st.reads <= 3;
    }
    if (s == "clock_regression_before_read") {
        f.st.available = 300; f.st.regress_on_read = 0; f.st.read_advance_ms = 0;
        return f.go() == FetchOutcome::ClockFault && nothing(f.ev);
    }
    if (s == "clock_regression_during_read") {
        f.st.available = 900; f.st.regress_on_read = 2;
        return f.go({}, 100) == FetchOutcome::ClockFault && nothing(f.ev);
    }
    if (s == "cancel_before_connect") {
        f.cancel.store(true);
        return f.go() == FetchOutcome::Cancelled && f.st.reads == 0 && f.st.closes == 0 && nothing(f.ev);
    }
    if (s == "cancel_before_first_read") {
        f.st.cancel = &f.cancel; f.st.available = 300;
        struct Cx final : IConnectionStream {      // signals cancel from inside connect()
            std::atomic<bool>& c; std::size_t reads = 0, closes = 0;
            explicit Cx(std::atomic<bool>& x) : c(x) {}
            bool connect(const ManifestItem&, StreamConnected& i) override {
                i.hops = {good_hop()}; i.http_status = 200; i.response_mime = "text/plain";
                c.store(true); return true; }
            StreamRead read(std::uint8_t*, std::size_t) override { ++reads; return {StreamState::EndOfStream, 0}; }
            void close() override { ++closes; }
        } cx(f.cancel);
        clk.now = 1000; BoundedFetchDriver d(clk, signer(), {}, 256);
        return d.fetch(FetchRequest{f.manifest_id, f.correlation_id, f.it}, cx, f.cancel, f.ev) == FetchOutcome::Cancelled &&
               cx.reads == 0 && cx.closes == 1 && nothing(f.ev);
    }
    if (s == "cancel_mid_stream_no_further_reads") {
        f.st.cancel = &f.cancel; f.st.cancel_after_reads = 3; f.st.available = 900;
        const auto r = f.go({}, 100);
        return r == FetchOutcome::Cancelled && f.st.reads == 3 && f.st.reads_after_signal == 0 &&
               nothing(f.ev) && f.st.closes == 1;
    }
    if (s == "cancel_at_end_of_stream") {          // cancel raised by the final read
        f.st.cancel = &f.cancel; f.st.cancel_after_reads = 1; f.st.available = 50;
        // read 1 returns data and raises cancel; the loop must not issue read 2
        const auto r = f.go();
        return r == FetchOutcome::Cancelled && f.st.reads == 1 && nothing(f.ev);
    }
    if (s == "read_overrun_rejected") {
        f.st.overrun = true;
        return f.go() == FetchOutcome::StreamFailed && nothing(f.ev);
    }
    if (s == "zero_length_data_rejected") {
        f.st.zero_data = true;
        return f.go() == FetchOutcome::StreamFailed && nothing(f.ev);
    }
    if (s == "close_called_once_every_path") {
        for (int path = 0; path < 6; ++path) {
            Fixture g;
            switch (path) {
                case 0: g.st.available = 10; break;                              // ok
                case 1: g.st.connect_ok = false; break;                          // connect failed
                case 2: g.st.available = cap * 4; break;                         // oversized
                case 3: g.st.available = 10; g.st.fail_after_available = true; break;
                case 4: g.st.connect_advance_ms = 20000; break;                  // timeout
                default: g.st.available = 0; break;                              // incomplete
            }
            g.go();
            if (g.st.closes != 1) return false;
        }
        return true;
    }
    if (s == "invalid_limits_rejected") {
        RestrictedFetchLimits l; l.max_bytes = 0;
        RestrictedFetchLimits l2; l2.total_timeout_ms = 1;       // below connect timeout
        RestrictedFetchLimits l3; l3.max_redirects = 9;
        f.st.available = 10;
        const bool a = f.go(l) == FetchOutcome::InvalidArguments && nothing(f.ev);
        const bool b = f.go(l2) == FetchOutcome::InvalidArguments && nothing(f.ev);
        const bool c = f.go(l3) == FetchOutcome::InvalidArguments && nothing(f.ev);
        return a && b && c && f.st.reads == 0;
    }
    if (s == "invalid_item_rejected") {
        f.it.id = 0;  const bool a = f.go() == FetchOutcome::InvalidArguments;
        f.it = item(); f.it.max_bytes = 0; const bool b = f.go() == FetchOutcome::InvalidArguments;
        const bool c = f.go({}, 0) == FetchOutcome::InvalidArguments;
        const bool d = f.go({}, 1u << 20) == FetchOutcome::InvalidArguments;
        return a && b && c && d && nothing(f.ev) && f.st.closes == 0;
    }
    if (s == "invalid_signer_rejected") {
        AttestationSigner weak(std::vector<std::uint8_t>(8, 1), clk);
        clk.now = 1000; BoundedFetchDriver d(clk, weak, {}, 256);
        f.st.available = 10;
        return d.fetch(FetchRequest{f.manifest_id, f.correlation_id, f.it}, f.st, f.cancel, f.ev) == FetchOutcome::InvalidArguments &&
               nothing(f.ev) && f.st.reads == 0;
    }
    if (s == "too_many_hops_rejected") {
        f.st.available = 10; f.st.hops = std::vector<AttestedHop>(MaxAttestedHops + 1, good_hop());
        const bool a = f.go() == FetchOutcome::ConnectFailed && nothing(f.ev);
        f.st.hops.assign(6, good_hop());
        RestrictedFetchLimits l; l.max_redirects = 2;      // 3 hops = 2 redirects is ok, 4 is not
        Fixture g; g.st.available = 10; g.st.hops.assign(4, good_hop());
        const bool b = g.go(l) == FetchOutcome::ConnectFailed && nothing(g.ev);
        return a && b;
    }
    if (s == "attestation_binds_content") {
        f.st.available = 300;
        if (f.go() != FetchOutcome::Ok || !verifier().verify(f.ev.attestation)) return false;
        FetchEvidence tampered = f.ev;
        tampered.bytes[0] ^= 1;                         // swapped bytes: hash no longer matches
        return sha256(tampered.bytes) != tampered.attestation.content_sha256 &&
               sha256(f.ev.bytes) == f.ev.attestation.content_sha256 &&
               f.ev.attestation.content_size == 300;
    }
    if (s == "driver_sets_ids_and_complete") {
        f.st.available = 64;
        if (f.go() != FetchOutcome::Ok) return false;
        const auto& o = f.ev.attestation.observed;
        return o.manifest_id == 101 && o.correlation_id == 303 && o.item_id == 7 && o.complete &&
               o.http_status == 200 && o.hops.size() == 1 && f.ev.attestation.nonce != 0 &&
               f.ev.attestation.issued_at_ms == 1000;
    }
    if (s == "partial_transfer_leaves_no_evidence") {
        f.st.available = 600; f.st.fail_after_available = true;
        f.ev.bytes = {1, 2, 3}; f.ev.attested = true;      // stale evidence must be cleared
        return f.go({}, 100) == FetchOutcome::StreamFailed && nothing(f.ev);
    }
    if (s == "replayed_driver_output_refused") {
        clk.now = 1000; f.st.available = 200;
        BoundedFetchDriver d(clk, signer(), {}, 256);
        FetchEvidence ev; std::atomic<bool> c{false};
        if (d.fetch(FetchRequest{f.manifest_id, f.correlation_id, f.it}, f.st, c, ev) != FetchOutcome::Ok) return false;
        struct Replay final : IRestrictedFetcher {
            FetchEvidence saved;
            bool acquire(const FetchRequest&, const std::atomic<bool>&, FetchEvidence& o) override { o = saved; return true; }
        } replay; replay.saved = ev;
        Store store; Scan scan; Yes yes; std::atomic<bool> cancel{false};
        NonceLedger ledger(clk, ReplayPolicy{});
        RetrievalPipeline p(replay, store, scan, yes, verifier(), ledger);
        const auto first = p.submit(manifest(), cancel).get();
        const auto second = p.submit(manifest(), cancel).get();
        return !first.admitted.empty() && second.admitted.empty();
    }
    std::cerr << "unknown scenario " << s << '\n';
    return false;
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const bool ok = run(argv[1]);
    std::cout << (ok ? "PASS" : "FAIL") << " bounded fetch driver " << argv[1] << '\n';
    return ok ? 0 : 1;
}
