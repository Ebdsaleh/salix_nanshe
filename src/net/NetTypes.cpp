#include <net/NetTypes.h>
namespace nanshe::net {
const char* transport_failure_name(TransportFailure f) noexcept {
    switch (f) {
    case TransportFailure::None: return "none";
    case TransportFailure::Cancelled: return "cancelled";
    case TransportFailure::DeadlineExceeded: return "deadline-exceeded";
    case TransportFailure::BadDial: return "bad-dial";
    case TransportFailure::SocketError: return "socket-error";
    case TransportFailure::ConnectRefused: return "connect-refused";
    case TransportFailure::ConnectTimeout: return "connect-timeout";
    case TransportFailure::TlsHandshakeFailed: return "tls-handshake-failed";
    case TransportFailure::TlsUntrusted: return "tls-untrusted-certificate";
    case TransportFailure::TlsNameMismatch: return "tls-hostname-mismatch";
    case TransportFailure::SendFailed: return "send-failed";
    case TransportFailure::ResponseTimeout: return "response-timeout";
    case TransportFailure::HeaderTooLarge: return "header-too-large";
    case TransportFailure::BadResponse: return "bad-http-response";
    case TransportFailure::UnsupportedEncoding: return "unsupported-content-encoding";
    case TransportFailure::AmbiguousLength: return "ambiguous-message-length";
    case TransportFailure::Truncated: return "truncated-body";
    case TransportFailure::ReadFailed: return "read-failed";
    case TransportFailure::ResolverTimeout: return "dns-timeout";
    case TransportFailure::ResolverFailed: return "dns-failed";
    case TransportFailure::ResolverNotFound: return "dns-not-found";
    case TransportFailure::Unsupported: return "unsupported-platform";
    case TransportFailure::PeerMismatch: return "peer-mismatch";
    }
    return "unknown";
}
bool header_binding_valid(const HeaderBinding& b) noexcept {
    if (b.host.empty() || b.host.size() > 253 || b.headers.size() > 8) return false;
    for (const auto& h : b.headers) {
        if (h.first.empty() || h.first.size() > 64 || h.second.size() > 512) return false;
        for (const unsigned char c : h.first)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false;
        for (const unsigned char c : h.second)
            if (c < 0x20 || c > 0x7e) return false;          // no CR/LF/control: no header injection
        // Connection-level framing headers are owned by the transport.
        std::string n; for (const char c : h.first) n.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
        if (n == "host" || n == "content-length" || n == "transfer-encoding" || n == "connection" ||
            n == "accept-encoding" || n == "user-agent") return false;
    }
    return true;
}
} // namespace nanshe::net
