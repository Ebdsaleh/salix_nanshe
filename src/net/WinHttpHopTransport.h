#pragma once
// Windows HTTPS hop transport over WinHTTP for Salix DataPacket's IHopTransport port (M01).
// Opt-in only: built when NANSHE_ENABLE_NET=ON (default OFF on Windows).
//
// STATUS: written in the portable sandbox, NOT compiled or run there (no Windows toolchain).
// Owner-native MSVC compilation and live validation on ERIDU are required before relying on it.
//
// Enforcement model (differs from the POSIX OpenSSL adapter; see ONLINE_RESEARCH_V1.md):
//   * direct connection only (WINHTTP_ACCESS_TYPE_NO_PROXY), so the TCP peer is the server;
//   * automatic redirects, cookies, authentication and keep-alive disabled; RedirectingStream
//     revalidates every redirect itself;
//   * TLS 1.2+ only; WinHTTP's default server-certificate validation (chain + host name) is
//     kept - no SECURITY_FLAG_IGNORE_* is ever set - so no request is sent on a TLS failure;
//   * WinHTTP resolves the host name itself. At WINHTTP_CALLBACK_STATUS_CONNECTING_TO_SERVER
//     (before the TCP connect) and again at CONNECTED_TO_SERVER the address WinHTTP uses is
//     compared with the DataPacket pin; on mismatch the request handle is closed and the hop
//     is reported as a peer mismatch (fail closed). Residuals to verify natively: that the
//     close from the watchdog aborts before any packet is sent, and that round-robin DNS can
//     cause spurious refusals (a Winsock+Schannel adapter would remove both).
//   * a watchdog thread closes the request handle at the absolute deadline or on cancel,
//     which aborts any blocking WinHTTP call (documented WinHTTP cancellation).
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
struct WinHttpTransportConfig {
    std::uint64_t connect_timeout_ms = 10000;
    std::uint64_t io_timeout_ms = 10000;
    std::uint64_t total_timeout_ms = 30000;
    std::size_t max_header_bytes = 16384;
    std::string user_agent = "Nanshe/1.0 (operator-initiated local research)";
    std::string accept = "text/html, application/xhtml+xml;q=0.9, text/plain;q=0.8, application/json;q=0.8";
    HeaderBinding binding;
};
class WinHttpHopTransport final : public INativeHopTransport {
public:
    WinHttpHopTransport(const salix::datapacket::IMonotonicClock& clock, const std::atomic<bool>& cancelled,
                        WinHttpTransportConfig config);
    ~WinHttpHopTransport() override;
    WinHttpHopTransport(const WinHttpHopTransport&) = delete;
    WinHttpHopTransport& operator=(const WinHttpHopTransport&) = delete;
    void arm() override;
    bool open(const salix::datapacket::HopDial& dial, salix::datapacket::HopResponse& response) override;
    salix::datapacket::StreamRead read(std::uint8_t* buffer, std::size_t capacity) override;
    void close() override;
    TransportFailure last_failure() const noexcept override { return failure_; }
    const std::vector<NetHopEvidence>& evidence() const noexcept override { return evidence_; }
    bool ready() const noexcept override;
    struct Impl;   // public for the C callback trampoline only
private:
    std::unique_ptr<Impl> impl_;
    const salix::datapacket::IMonotonicClock& clock_;
    const std::atomic<bool>& cancelled_;
    WinHttpTransportConfig config_;
    TransportFailure failure_ = TransportFailure::None;
    std::vector<NetHopEvidence> evidence_;
    bool armed_ = false;
    std::uint64_t deadline_ms_ = 0;
};
} // namespace nanshe::net
