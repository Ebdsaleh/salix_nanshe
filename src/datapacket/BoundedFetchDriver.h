#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/Manifest.h>
#include <datapacket/MonotonicClock.h>
#include <datapacket/ReplayLedger.h>
#include <datapacket/RestrictedFetchBudget.h>
#include <datapacket/RetrievalPipeline.h>

namespace salix::datapacket {
// Abstract connection to one item. Production code would wrap a real socket; this
// library ships none (live HTTPS stays disabled). The stream reports only hop
// FACTS and bytes. It never supplies completeness, size, hash, IDs, nonce or
// timestamps, and it never holds the signer: the driver derives those itself.
struct StreamConnected {
    std::vector<AttestedHop> hops;      // first = requested URL, last = final response
    std::uint16_t http_status = 0;
    std::string response_mime;
    bool has_declared_length = false;   // e.g. Content-Length
    std::uint64_t declared_length = 0;
};
enum class StreamState { Data, EndOfStream, Failed };
struct StreamRead {
    StreamState state = StreamState::Failed; // fail-closed default
    std::size_t count = 0;                   // bytes written to the buffer (Data only)
};
class IConnectionStream {
public:
    virtual ~IConnectionStream() = default;
    virtual bool connect(const ManifestItem&, StreamConnected&) { return false; }
    // Must write at most `capacity` bytes. A blocking read cannot be pre-empted by
    // the driver, so a real stream MUST enforce its own socket timeouts (deferred).
    virtual StreamRead read(std::uint8_t*, std::size_t) { return StreamRead{}; }
    virtual void close() {}                  // always called exactly once after connect()
    // A stream that enforces redirect or time limits itself (RedirectingStream) reports
    // exactly what it enforces. The driver refuses a stream that would allow more than
    // the driver's own limits, before any dial. A stream that reports nothing can only
    // be bounded after the fact, so the driver refuses any multi-hop result from it.
    virtual bool enforced_limits(RestrictedFetchLimits&) const noexcept { return false; }
};

enum class FetchOutcome {
    Ok, Cancelled, TimedOut, Oversized, Incomplete, ConnectFailed, StreamFailed,
    ClockFault, SigningFailed, InvalidArguments, LimitsMismatch
};

// Smallest portable bounded fetch driver. Enforces, using an injected monotonic
// clock and RestrictedFetchBudget: the byte ceiling BEFORE any byte is retained,
// connect/total timeouts, cancellation before each read, and complete-or-nothing
// transfers. On every non-Ok outcome the evidence is cleared (no partial bytes, no
// attestation). On Ok, the attestation is signed by the driver's AttestationSigner
// over values it measured. It performs no DNS, socket, TLS or file I/O itself.
class BoundedFetchDriver final {
public:
    BoundedFetchDriver(const IMonotonicClock& clock, AttestationSigner& signer,
                       RestrictedFetchLimits limits = {}, std::size_t chunk_bytes = 4096)
        : clock_(clock), signer_(signer), limits_(limits), chunk_bytes_(chunk_bytes) {}
    FetchOutcome fetch(const FetchRequest& request, IConnectionStream& stream, const std::atomic<bool>& cancelled,
                       FetchEvidence& out);
private:
    const IMonotonicClock& clock_;
    AttestationSigner& signer_;
    RestrictedFetchLimits limits_;
    std::size_t chunk_bytes_;
};
} // namespace salix::datapacket
