#include <datapacket/BoundedFetchDriver.h>
#include <algorithm>
#include <utility>
namespace salix::datapacket {
namespace {
constexpr std::size_t MaxChunkBytes = 64u * 1024u;
struct CloseGuard {                       // close() runs exactly once after connect()
    IConnectionStream& stream;
    ~CloseGuard() { stream.close(); }
};
}

FetchOutcome BoundedFetchDriver::fetch(const ManifestItem& item, const FetchContext& context,
                                       IConnectionStream& stream,
                                       const std::atomic<bool>& cancelled,
                                       FetchEvidence& out) {
    out = FetchEvidence{};
    if (item.id == 0 || item.max_bytes == 0 || chunk_bytes_ == 0 ||
        chunk_bytes_ > MaxChunkBytes || !signer_.valid()) return FetchOutcome::InvalidArguments;

    RestrictedFetchBudget budget;
    const std::uint64_t start = clock_.now_ms();
    std::uint64_t last = start;
    // Fills `now`; false means the clock went backwards (never trusted, fail closed).
    auto tick = [&](std::uint64_t& now) {
        now = clock_.now_ms();
        if (now < last) return false;
        last = now;
        return true;
    };
    if (cancelled.load()) return FetchOutcome::Cancelled;
    if (!budget.begin(item.max_bytes, limits_, start)) return FetchOutcome::InvalidArguments;
    const std::size_t cap = std::min<std::size_t>(item.max_bytes, limits_.max_bytes);

    StreamConnected info;
    CloseGuard guard{stream};
    const bool connected = stream.connect(item, info);
    std::uint64_t now = 0;
    if (!tick(now)) return FetchOutcome::ClockFault;
    if (cancelled.load()) return FetchOutcome::Cancelled;
    if (!connected) return FetchOutcome::ConnectFailed;
    if (now - start > limits_.total_timeout_ms ||
        now - start > limits_.connect_timeout_ms) return FetchOutcome::TimedOut;
    if (info.hops.empty() || info.hops.size() > MaxAttestedHops ||
        info.hops.size() - 1 > limits_.max_redirects) return FetchOutcome::ConnectFailed;
    if (!budget.connected(now)) return FetchOutcome::StreamFailed;
    for (std::size_t i = 1; i < info.hops.size(); ++i)   // per-hop timing is CP7
        if (!budget.redirect(now) || !budget.connected(now)) return FetchOutcome::StreamFailed;
    if (info.has_declared_length &&
        (info.declared_length > cap)) return FetchOutcome::Oversized;
    if (info.has_declared_length && info.declared_length == 0) return FetchOutcome::Incomplete;

    std::vector<std::uint8_t> bytes;          // retained only after the budget accepts
    std::vector<std::uint8_t> scratch(chunk_bytes_);
    for (;;) {
        if (cancelled.load()) return FetchOutcome::Cancelled;   // no read after the signal
        if (!tick(now)) return FetchOutcome::ClockFault;
        if (now - start > limits_.total_timeout_ms) return FetchOutcome::TimedOut;
        const std::size_t remaining = cap - bytes.size();
        // One byte past the ceiling is requested so an overrun is detected, never stored.
        const std::size_t want = std::min(chunk_bytes_, remaining + 1);
        const StreamRead r = stream.read(scratch.data(), want);
        if (!tick(now)) return FetchOutcome::ClockFault;
        if (now - start > limits_.total_timeout_ms) return FetchOutcome::TimedOut;
        if (r.state == StreamState::Failed) return FetchOutcome::StreamFailed;
        if (r.state == StreamState::EndOfStream) {
            if (cancelled.load()) return FetchOutcome::Cancelled;
            if (bytes.empty()) return FetchOutcome::Incomplete;
            if (info.has_declared_length && info.declared_length != bytes.size())
                return FetchOutcome::Incomplete;
            if (!budget.finish(now)) return FetchOutcome::StreamFailed;
            break;
        }
        if (r.count == 0 || r.count > want) return FetchOutcome::StreamFailed;
        if (r.count > remaining) return FetchOutcome::Oversized;  // before buffering
        if (!budget.chunk(r.count, now)) return FetchOutcome::StreamFailed;
        bytes.insert(bytes.end(), scratch.begin(),
                     scratch.begin() + static_cast<std::ptrdiff_t>(r.count));
    }

    TransportObservation obs;
    obs.manifest_id = context.manifest_id;
    obs.correlation_id = context.correlation_id;
    obs.item_id = item.id;
    obs.hops = std::move(info.hops);
    obs.http_status = info.http_status;
    obs.response_mime = std::move(info.response_mime);
    obs.complete = budget.finished();         // true only after a full, in-budget transfer
    FetchEvidence ev;
    if (!signer_.issue(obs, bytes, ev.attestation)) return FetchOutcome::SigningFailed;
    ev.bytes = std::move(bytes);
    ev.attested = true;
    out = std::move(ev);
    return FetchOutcome::Ok;
}
} // namespace salix::datapacket
