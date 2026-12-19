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

FetchOutcome BoundedFetchDriver::fetch(const FetchRequest& request, IConnectionStream& stream,
                                       const std::atomic<bool>& cancelled,
                                       FetchEvidence& out) {
    out = FetchEvidence{};
    const ManifestItem& item = request.item;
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

    // Authority check BEFORE any connection: a walker allowed more than this driver allows
    // (or enforcing an invalid set) is refused without resolving or dialing anything.
    RestrictedFetchLimits walker_limits;
    const bool walker_reports = stream.enforced_limits(walker_limits);
    if (walker_reports && !limits_within(walker_limits, limits_)) return FetchOutcome::LimitsMismatch;
    StreamConnected info;
    CloseGuard guard{stream};
    const bool connected = stream.connect(item, info);
    std::uint64_t now = 0;
    if (!tick(now)) return FetchOutcome::ClockFault;
    if (cancelled.load()) return FetchOutcome::Cancelled;
    if (!connected) return FetchOutcome::ConnectFailed;
    if (now - start > limits_.total_timeout_ms) return FetchOutcome::TimedOut;
    if (info.hops.empty() || info.hops.size() > MaxAttestedHops ||
        info.hops.size() - 1 > limits_.max_redirects) return FetchOutcome::ConnectFailed;
    // Redirect chains are only accepted from a walker that proved its limits (see above).
    if (info.hops.size() > 1 && !walker_reports) return FetchOutcome::LimitsMismatch;
    // Each hop gets its own connect allowance; RedirectingStream enforces them one by one.
    if (now - start > limits_.connect_timeout_ms * info.hops.size()) return FetchOutcome::TimedOut;
    // Per-hop connect timing belongs to the transport (RedirectingStream measures every
    // hop with its own clock readings); the driver bounds the whole connect phase above.
    // The budget is advanced through its hop phases at the start time so that only its
    // redirect-count and phase rules apply here, not a connect window that would wrongly
    // be measured across all hops. Total time and bytes are enforced from `now` below.
    if (!budget.connected(start)) return FetchOutcome::StreamFailed;
    for (std::size_t i = 1; i < info.hops.size(); ++i)
        if (!budget.redirect(start) || !budget.connected(start)) return FetchOutcome::StreamFailed;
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
    obs.manifest_id = request.manifest_id;
    obs.correlation_id = request.correlation_id;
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
