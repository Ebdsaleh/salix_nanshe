#pragma once
// Nanshe live reading fetcher (M01): the trusted, deadline-aware composition required by
// NSH-ARCH-001 before any real HTTPS request is enabled.
//
//   OnlineGate (default OFFLINE, explicit operator opt-in)
//   -> host rules (no localhost/.local/.internal/metadata names; DataPacket URL policy)
//   -> SystemResolver (real OS DNS, bounded wait)
//   -> RedirectingStream (DataPacket): validates the WHOLE answer set (public IPv4 only),
//      pins the first answer, re-resolves and re-validates on every redirect, refuses
//      downgrade/loops/ports, checks the OS-reported socket peer equals the pin, and the
//      TLS chain + hostname flags reported by the platform TLS stack
//   -> platform hop transport (POSIX: OpenSSL over a socket dialed to the pin; Windows:
//      WinHTTP, see WinHttpHopTransport.h) with real socket deadlines and cancellation
//   -> BoundedFetchDriver (DataPacket): byte ceiling before buffering, total deadline,
//      completeness, then signs the observation with a per-process random session key.
// The result is DataPacket FetchEvidence, consumed by ReadingConsignment (or the
// RetrievalPipeline for files), which re-verifies the signed observation itself.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/RetrievalPipeline.h>
#include <net/NetTypes.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
namespace nanshe::net {
class OnlineGate {
public:
    bool online() const noexcept { return on_.load(); }
    void enable() noexcept { on_.store(true); }
    void disable() noexcept { on_.store(false); }
private:
    std::atomic<bool> on_{false};
};
// Hostnames refused before DNS: loopback/local/internal/metadata naming conventions.
bool host_name_permitted(const std::string& host) noexcept;
struct FetchDiagnosis {
    bool ok = false;
    std::string category;              // one stable token, e.g. "dns-private-address"
    std::string detail;                // bounded, no secrets, no payload
    std::string final_url;
    std::vector<NetHopEvidence> hops;  // OS-derived observations per dialed hop
    std::uint64_t elapsed_ms = 0;
};
struct LiveFetchSettings {
    salix::datapacket::RestrictedFetchLimits limits{};   // DataPacket ceilings apply
    std::uint64_t resolve_timeout_ms = 5000;
    std::string ca_file;                                 // empty: system trust store
};
// Per-process HMAC attestation keys from the OS CSPRNG (signer and verifier are distinct
// objects; the key never leaves this process and is regenerated every run).
struct SessionAttestation {
    std::unique_ptr<salix::datapacket::AttestationSigner> signer;
    std::unique_ptr<salix::datapacket::HmacAttestationVerifier> verifier;
    bool valid() const noexcept { return signer && verifier && signer->valid() && verifier->valid(); }
};
SessionAttestation make_session_attestation(const salix::datapacket::IMonotonicClock& clock);

struct TransportSettings {
    std::uint64_t connect_timeout_ms = 10000, io_timeout_ms = 10000, total_timeout_ms = 30000;
    std::string ca_file;
    HeaderBinding binding;
};
class LiveReadingFetcher final : public salix::datapacket::IRestrictedFetcher {
public:
    using ResolverFactory = std::function<std::unique_ptr<salix::datapacket::IResolver>(const std::atomic<bool>&)>;
    using TransportFactory = std::function<std::unique_ptr<INativeHopTransport>(
        const salix::datapacket::IMonotonicClock&, const std::atomic<bool>&, const TransportSettings&)>;
    LiveReadingFetcher(const OnlineGate& gate, salix::datapacket::AttestationSigner& signer,
                       const salix::datapacket::IMonotonicClock& clock, LiveFetchSettings settings = {});
    // Extra headers bound to one exact host (provider API credential). Replaces earlier.
    bool bind_headers(HeaderBinding binding);
    void clear_headers();
    bool acquire(const salix::datapacket::FetchRequest& request, const std::atomic<bool>& cancelled,
                 salix::datapacket::FetchEvidence& result) override;
    FetchDiagnosis diagnosis(std::uint64_t item_id) const;
    // Test seam ONLY (used by focused tests to aim the real transport at a loopback TLS test
    // server or to script DNS). The production composition never calls it.
    void set_factories_for_test(ResolverFactory resolver, TransportFactory transport);
private:
    const OnlineGate& gate_;
    salix::datapacket::AttestationSigner& signer_;
    const salix::datapacket::IMonotonicClock& clock_;
    LiveFetchSettings settings_;
    HeaderBinding binding_;
    ResolverFactory resolver_factory_;
    TransportFactory transport_factory_;
    mutable std::mutex mutex_;
    std::map<std::uint64_t, FetchDiagnosis> diagnoses_;
};
// Platform transport used by the production composition (POSIX OpenSSL / Windows WinHTTP).
std::unique_ptr<INativeHopTransport> make_platform_transport(const salix::datapacket::IMonotonicClock& clock,
                                                             const std::atomic<bool>& cancelled,
                                                             const TransportSettings& settings);
const char* redirect_failure_name(salix::datapacket::RedirectFailure f) noexcept;
const char* pin_verdict_name(salix::datapacket::PinVerdict v) noexcept;
const char* fetch_outcome_name(salix::datapacket::FetchOutcome o) noexcept;
} // namespace nanshe::net
