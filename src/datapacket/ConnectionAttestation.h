#pragma once
#include <datapacket/MonotonicClock.h>
#include <datapacket/Sha256.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace salix::datapacket {
// Longest response MIME value an attestation can sign; adapters are bounded by the same number.
inline constexpr std::size_t MaxResponseMimeBytes = 96;
// TRUST BOUNDARY (read before changing).
//  * The TRANSPORT observes the connection. Only the composition root creates an
//    AttestationSigner and hands it to trusted transport code; the pipeline is
//    given ONLY an IAttestationVerifier. The signer and the HMAC verifier are
//    unrelated types: a verifier reference cannot be cast, converted or
//    dynamic_cast back into signing capability, and the verifier has no signing
//    member (fixed in CP5; CP4 used one class for both, so any holder of the
//    verifier reference could cast to it and sign arbitrary observations).
//  * The pipeline never reads the legacy NetworkHop booleans, status or MIME from
//    FetchEvidence; it independently re-applies URL/IP policy to the signed
//    observation.
//  * ESTABLISHED: API-level capability separation, fail-closed defaults, and
//    (with BoundedFetchDriver) derivation of completeness, size, content hash,
//    IDs, nonce and timestamp by trusted driver code rather than by the stream.
//  * NOT ESTABLISHED: confidentiality of the key against other code in the same
//    process (no memory isolation exists in portable C++; the verifier holds the
//    same symmetric key), genuine socket/TLS truth, or asymmetric
//    non-forgeability. Whoever can read this process's memory can sign. Real
//    isolation needs a separate signer process or an asymmetric key in an OS key
//    store with a verify-only pipeline; see docs/DATAPACKET_V1.md. Do not describe
//    this MAC as cryptographic proof of what a socket did.
inline constexpr std::size_t MaxAttestedHops = 5;
inline constexpr std::size_t MaxAttestedAddresses = 16;
inline constexpr std::size_t MinAttestationKeyBytes = 32;

struct AttestedHop {
    std::string url;
    std::vector<std::string> resolved_ips; // validated DNS answers
    std::string dialed_ip;                 // address the transport chose to dial
    std::string connected_ip;              // peer of the established socket
    bool tls_chain_validated = false;
    bool tls_hostname_validated = false;
    // Transport's monotonic clock (same domain as the signer): when the answer set was
    // resolved and when the dial happened. The pipeline requires resolved <= dialed,
    // dialed - resolved <= MaxResolutionAgeMs, dialed <= issued_at_ms, and (per hop)
    // resolved >= previous hop's dialed, which forces a fresh resolution per hop.
    std::uint64_t resolved_at_ms = 0;
    std::uint64_t dialed_at_ms = 0;
    // Redirect linkage (CP7). A hop that redirected records the redirect status and the
    // raw Location value it received; the LAST hop has redirect_status 0 and an empty
    // location (its status is TransportObservation::http_status). The pipeline re-derives
    // the next hop's URL from this Location itself, so a chain whose hops are not linked
    // by a verified redirect is refused. Scripted-contract evidence, not socket truth.
    std::uint16_t redirect_status = 0;
    std::string location;
};
struct TransportObservation {
    std::uint64_t manifest_id = 0, correlation_id = 0, item_id = 0;
    std::vector<AttestedHop> hops;
    std::uint16_t http_status = 0;
    std::string response_mime;
    bool complete = false; // whole body received within limits, nothing truncated
};
struct ConnectionAttestation {
    TransportObservation observed;
    std::uint64_t nonce = 0;
    std::uint64_t issued_at_ms = 0; // signer's monotonic clock at signing; bounds replay lifetime
    std::uint32_t content_size = 0;
    Digest content_sha256{};
    Digest tag{}; // HMAC-SHA256 over the canonical body
};

// Fail closed by default: nothing verifies unless a real verifier is injected.
class IAttestationVerifier {
public:
    virtual ~IAttestationVerifier() = default;
    virtual bool verify(const ConnectionAttestation&) const { return false; }
};

// Verify-only view of the key. This is what the pipeline receives. No member
// can create an attestation, and it is not related to AttestationSigner.
class HmacAttestationVerifier final : public IAttestationVerifier {
public:
    explicit HmacAttestationVerifier(std::vector<std::uint8_t> key)
        : key_(std::move(key)) {}
    HmacAttestationVerifier(const HmacAttestationVerifier&) = delete;
    HmacAttestationVerifier& operator=(const HmacAttestationVerifier&) = delete;
    ~HmacAttestationVerifier();
    bool valid() const noexcept { return key_.size() >= MinAttestationKeyBytes; }
    bool verify(const ConnectionAttestation&) const override;
private:
    std::vector<std::uint8_t> key_;
};

// Signing capability. Hand it only to trusted transport code (BoundedFetchDriver
// or a vetted adapter). The key must come from an OS CSPRNG when a real adapter
// exists (not implemented here); it is never serialised. issue() signs whatever
// observation its caller supplies, so every holder is trusted; keep the holder set
// to the driver. Destruction wipes the key best-effort only (the compiler, swap or
// core dumps may keep copies).
class AttestationSigner final {
public:
    AttestationSigner(std::vector<std::uint8_t> key, const IMonotonicClock& clock)
        : key_(std::move(key)), clock_(clock) {}
    AttestationSigner(const AttestationSigner&) = delete;
    AttestationSigner& operator=(const AttestationSigner&) = delete;
    ~AttestationSigner();
    bool valid() const noexcept { return key_.size() >= MinAttestationKeyBytes; }
    // Refuses malformed or oversized input and never signs with an invalid key.
    // Applies no security policy: the verifying pipeline does.
    bool issue(const TransportObservation&, const std::vector<std::uint8_t>& content,
               ConnectionAttestation& out);
private:
    std::vector<std::uint8_t> key_;
    const IMonotonicClock& clock_;
    std::atomic<std::uint64_t> nonce_{1};
};

Digest hmac_sha256(const std::vector<std::uint8_t>& key,
                   const std::vector<std::uint8_t>& message);
// Deterministic canonical body that the tag covers; false if a field is out of bounds.
bool encode_attestation_body(const ConnectionAttestation&, std::vector<std::uint8_t>& out);
} // namespace salix::datapacket
