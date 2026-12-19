#pragma once
#include <datapacket/Sha256.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace salix::datapacket {
// TRUST BOUNDARY (read before changing).
//  * The TRANSPORT observes the connection. Only transport code may hold an
//    AttestationAuthority and call issue(). It states what it observed
//    (peer address, certificate-chain and hostname results, completeness) and
//    binds that statement to the exact content bytes, the manifest/item and a
//    unique nonce with HMAC-SHA256.
//  * The PIPELINE holds only an IAttestationVerifier. It never reads the
//    legacy NetworkHop booleans, response status or MIME from FetchEvidence;
//    it independently re-applies URL/IP policy to the signed observation.
//  * A struct, a private constructor or a bool proves nothing. The MAC key is
//    the only secret. Code that holds the key (anything in the transport's
//    trust domain) CAN still lie; this binds claims to a key holder and to the
//    bytes, it does not make a compromised in-process transport trustworthy.
//    Process/privilege isolation of the signer, an asymmetric scheme so the
//    verifier cannot sign, and socket-derived observations in a real adapter
//    are later gates (see docs/DATAPACKET_V1.md).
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

// Holder of the MAC key. Keep it on the transport side; hand the pipeline only
// the IAttestationVerifier view. The key must come from an OS CSPRNG when a
// real adapter exists (not implemented here); it is never serialised.
class AttestationAuthority final : public IAttestationVerifier {
public:
    explicit AttestationAuthority(std::vector<std::uint8_t> key)
        : key_(std::move(key)) {}
    bool valid() const noexcept { return key_.size() >= MinAttestationKeyBytes; }
    // Signs a faithful statement about `content`; refuses malformed or
    // oversized input and never signs with an invalid key. Does not apply
    // security policy: the verifying pipeline does.
    bool issue(const TransportObservation&, const std::vector<std::uint8_t>& content,
               ConnectionAttestation& out);
    bool verify(const ConnectionAttestation&) const override;
private:
    std::vector<std::uint8_t> key_;
    std::atomic<std::uint64_t> nonce_{1};
};

Digest hmac_sha256(const std::vector<std::uint8_t>& key,
                   const std::vector<std::uint8_t>& message);
// Deterministic canonical body that the tag covers; false if a field is out of bounds.
bool encode_attestation_body(const ConnectionAttestation&, std::vector<std::uint8_t>& out);
} // namespace salix::datapacket
