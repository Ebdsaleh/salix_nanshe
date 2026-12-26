#pragma once
// Real POSIX (Linux/OpenBSD/macOS) HTTPS hop transport over OpenSSL, implementing Salix
// DataPacket's IHopTransport port for RedirectingStream (M01, NSH-ARCH-001 underlying gap).
//
// What is OS/TLS-derived rather than asserted:
//   * the TCP connection is made to EXACTLY the pinned IPv4 address handed over by
//     RedirectingStream (HopDial::address), never to a re-resolved name;
//   * peer_ip comes from getpeername() on that connected socket;
//   * the TLS chain is verified by OpenSSL against the system trust store (or an explicit
//     CA bundle), SNI is the hop host and the hostname is checked by X509_check_host
//     (SSL_set1_host); TLS < 1.2 is refused;
//   * NO request byte is written unless both TLS checks passed. On a TLS failure the hop is
//     reported with the failing flags and RedirectingStream refuses it.
// Deadlines: every socket and TLS operation is non-blocking and waits with poll() against
// min(per-operation timeout, absolute deadline armed for the whole fetch), in 50 ms slices
// that also observe the shared cancellation flag. A stalled peer therefore cannot hold a
// call beyond the deadline (plus one slice). Only Content-Length, chunked or close_notify
// delimited identity bodies are accepted; any Content-Encoding other than identity, both a
// length and chunked framing, oversized headers or malformed framing fail closed.
#include <datapacket/MonotonicClock.h>
#include <datapacket/RedirectingStream.h>
#include <net/NetTypes.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace nanshe::net {
struct TlsTransportConfig {
    std::uint64_t connect_timeout_ms = 10000;   // TCP connect + TLS handshake, per hop
    std::uint64_t io_timeout_ms = 10000;        // idle limit for one read/write wait
    std::uint64_t total_timeout_ms = 30000;     // absolute, from arm()
    std::size_t max_header_bytes = 16384;
    std::string ca_file;                         // empty: system default trust store
    std::uint16_t port = 443;                    // DataPacket v1 URLs carry no port: 443.
                                                 // Tests may set a loopback test port; the
                                                 // production composition never does.
    std::string user_agent = "Nanshe/1.0 (operator-initiated local research)";
    std::string accept = "text/html, application/xhtml+xml;q=0.9, text/plain;q=0.8, application/json;q=0.8";
    HeaderBinding binding;                       // optional, host-bound extra headers
};
class PosixTlsHopTransport final : public INativeHopTransport {
public:
    PosixTlsHopTransport(const salix::datapacket::IMonotonicClock& clock,
                         const std::atomic<bool>& cancelled, TlsTransportConfig config);
    ~PosixTlsHopTransport() override;
    PosixTlsHopTransport(const PosixTlsHopTransport&) = delete;
    PosixTlsHopTransport& operator=(const PosixTlsHopTransport&) = delete;
    // Starts the absolute deadline for one fetch (open() arms itself if not armed).
    void arm() override;
    bool open(const salix::datapacket::HopDial& dial, salix::datapacket::HopResponse& response) override;
    salix::datapacket::StreamRead read(std::uint8_t* buffer, std::size_t capacity) override;
    void close() override;
    TransportFailure last_failure() const noexcept override { return failure_; }
    const std::vector<NetHopEvidence>& evidence() const noexcept override { return evidence_; }
    bool ready() const noexcept override;   // TLS context created and trust store loaded
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    const salix::datapacket::IMonotonicClock& clock_;
    const std::atomic<bool>& cancelled_;
    TlsTransportConfig config_;
    TransportFailure failure_ = TransportFailure::None;
    std::vector<NetHopEvidence> evidence_;
    bool armed_ = false;
    std::uint64_t deadline_ms_ = 0;
};
} // namespace nanshe::net
