#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/DnsPinning.h>
#include <datapacket/RedirectPolicy.h>
#include <datapacket/RestrictedFetchBudget.h>

namespace salix::datapacket {
// Offline per-hop redirect revalidation (CP7, portable ISO C++17).
//
// RedirectingStream is the transport-side redirect state machine. It resolves every hop
// through an injected IResolver, pins the first validated answer, dials ONLY that
// address through an injected IHopTransport, and checks the hop's peer, TLS evidence,
// status and Location BEFORE it authorises the next resolution or connection. It
// reports hop FACTS to BoundedFetchDriver, which signs them; the pipeline re-checks
// everything from the signed observation.
//
// IMPORTANT LIMIT: IHopTransport is an injected port. Everything it reports (peer
// address, TLS flags, certificate name, status, Location) is evidence supplied by
// that adapter. With a scripted adapter this proves what the contract does with
// simulated evidence; it does not prove a real socket was pinned or a real
// certificate was validated. This library ships no real adapter (live HTTPS stays
// disabled; socket-derived observations remain a deferred contract).
struct HopDial {
    std::string url;       // canonical URL of this hop (hop 0: the manifest URL as given)
    std::string host;
    std::string address;   // the ONLY address the adapter may dial (the pin)
};
struct HopResponse {
    std::string peer_ip;                  // address the adapter says it connected to
    bool tls_chain_validated = false;     // adapter-reported
    bool tls_hostname_validated = false;  // adapter-reported
    std::string tls_server_name;          // certificate/SNI name the adapter observed
    std::uint16_t status = 0;
    std::vector<std::string> locations;   // every Location header value received
    std::string mime;
    bool has_declared_length = false;
    std::uint64_t declared_length = 0;
};
class IHopTransport {
public:
    virtual ~IHopTransport() = default;
    // Fail-closed defaults: no authority to connect or read.
    virtual bool open(const HopDial&, HopResponse&) { return false; }
    virtual StreamRead read(std::uint8_t*, std::size_t) { return StreamRead{}; }
    // Closes the hop opened last. The stream calls it once per open() attempt.
    virtual void close() {}
};

enum class RedirectFailure {
    None, Cancelled, ClockFault, TimedOut, TooManyHops, InvalidRequestUrl, PinFailed,
    ConnectFailed, PeerMismatch, TlsUntrusted, CertificateNameMismatch, BadStatus,
    MissingLocation, AmbiguousLocation, BadLocation, Downgrade, Loop, UnexpectedLocation,
    InvalidLimits, BadObservation
};

// Bounds on what an adapter may hand over. They are checked on the raw observation
// BEFORE any field is compared, trusted or stored, so a future adapter cannot smuggle
// oversized, multi-line or non-ASCII metadata into the signed evidence.
inline constexpr std::size_t MaxHopLocations = 8;
inline constexpr std::size_t MaxPeerBytes = 45;          // longest textual IPv6
inline constexpr std::size_t MaxServerNameBytes = 253;
bool hop_response_well_formed(const HopResponse& r) noexcept;

class RedirectingStream final : public IConnectionStream {
public:
    // `cancelled` must outlive the stream (pass the flag given to the driver).
    RedirectingStream(const IMonotonicClock& clock, IResolver& resolver, IHopTransport& transport,
                      const std::atomic<bool>& cancelled, RestrictedFetchLimits limits = {})
        : clock_(clock), pinner_(clock, resolver), transport_(transport),
          cancelled_(cancelled), limits_(limits) {}
    bool connect(const ManifestItem& item, StreamConnected& info) override;
    bool enforced_limits(RestrictedFetchLimits& out) const noexcept override { out = limits_; return true; }
    StreamRead read(std::uint8_t* buffer, std::size_t capacity) override;
    void close() override;
    RedirectFailure failure() const noexcept { return failure_; }
    PinVerdict pin_verdict() const noexcept { return pin_verdict_; }
    LocationVerdict location_verdict() const noexcept { return location_verdict_; }
    std::size_t hops_dialed() const noexcept { return dialed_; }
private:
    bool run(const ManifestItem& item, StreamConnected& info);
    bool fail(RedirectFailure f) noexcept { failure_ = f; return false; }
    const IMonotonicClock& clock_;
    AddressPinner pinner_;
    IHopTransport& transport_;
    const std::atomic<bool>& cancelled_;
    RestrictedFetchLimits limits_;
    RedirectFailure failure_ = RedirectFailure::None;
    PinVerdict pin_verdict_ = PinVerdict::Pinned;
    LocationVerdict location_verdict_ = LocationVerdict::Ok;
    bool open_ = false;
    std::size_t dialed_ = 0;
};
} // namespace salix::datapacket
