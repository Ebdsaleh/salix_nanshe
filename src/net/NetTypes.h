#pragma once
// Nanshe native network adapters (M01). These implement Salix DataPacket's transport
// PORTS (IResolver, IHopTransport); DataPacket itself never depends on this directory.
#include <datapacket/RedirectingStream.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace nanshe::net {
// Typed transport failures, so deadline, cancellation, TLS and protocol outcomes no longer
// collapse into a generic connect/fetch error (NSH-ARCH-001).
enum class TransportFailure {
    None, Cancelled, DeadlineExceeded, BadDial, SocketError, ConnectRefused, ConnectTimeout,
    TlsHandshakeFailed, TlsUntrusted, TlsNameMismatch, SendFailed, ResponseTimeout,
    HeaderTooLarge, BadResponse, UnsupportedEncoding, AmbiguousLength, Truncated, ReadFailed,
    ResolverTimeout, ResolverFailed, ResolverNotFound, Unsupported, PeerMismatch
};
const char* transport_failure_name(TransportFailure f) noexcept;
// One hop's OS-derived observations (from the actual socket and TLS session).
struct NetHopEvidence {
    std::string host, dialed_ip, peer_ip;
    std::string tls_version, tls_cipher, cert_subject, cert_issuer;
    long verify_code = -1;            // OpenSSL X509_V_* or platform code; 0 = verified
    std::string verify_text;
    bool tls_chain_validated = false, tls_hostname_validated = false;
    bool request_sent = false;        // true only after the TLS checks passed
    unsigned status = 0;
    std::string mime, charset;
    bool chunked = false, has_length = false;
    std::uint64_t length = 0;
    std::uint64_t connect_ms = 0, handshake_ms = 0, headers_ms = 0;
};
struct HeaderBinding {
    // Extra request headers sent ONLY to this exact host (for example a provider API key).
    // Values are never logged or copied into evidence.
    std::string host;
    std::vector<std::pair<std::string, std::string>> headers;
};
bool header_binding_valid(const HeaderBinding& b) noexcept;
// A real platform hop transport: DataPacket's IHopTransport plus the OS-derived evidence
// and typed failures the composition reports.
class INativeHopTransport : public salix::datapacket::IHopTransport {
public:
    virtual void arm() = 0;                                   // absolute deadline for one fetch
    virtual TransportFailure last_failure() const noexcept = 0;
    virtual const std::vector<NetHopEvidence>& evidence() const noexcept = 0;
    virtual bool ready() const noexcept = 0;
};
} // namespace nanshe::net
