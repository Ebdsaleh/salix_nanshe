#include <net/PosixTlsHopTransport.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <string_view>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

namespace nanshe::net {
using salix::datapacket::HopDial;
using salix::datapacket::HopResponse;
using salix::datapacket::StreamRead;
using salix::datapacket::StreamState;

namespace {
constexpr std::uint64_t SliceMs = 50;
constexpr std::size_t MaxLineBytes = 8192;
constexpr std::size_t MaxHeaders = 100;
constexpr std::size_t MaxChunkLine = 1024;
constexpr int MaxInterimResponses = 3;

std::string lower(std::string_view s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return r;
}
std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}
std::string printable(std::string_view s, std::size_t cap) {
    std::string r;
    for (const unsigned char c : s) {
        if (r.size() >= cap) break;
        r.push_back(c >= 0x20 && c <= 0x7e ? static_cast<char>(c) : '?');
    }
    return r;
}
bool mime_token(std::string_view s) {
    if (s.empty() || s.size() > 96) return false;
    std::size_t slash = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '/') { if (slash || i == 0 || i + 1 == s.size()) return false; slash = i; continue; }
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '!' || c == '#' || c == '$' ||
              c == '&' || c == '^' || c == '_' || c == '.' || c == '+' || c == '-')) return false;
    }
    return slash != 0;
}
// Request target (path + query) from a DataPacket-canonical https URL; fragments dropped.
std::string request_target(const std::string& url, const std::string& host) {
    const std::string prefix = "https://" + host;
    std::string rest = url.size() >= prefix.size() ? url.substr(prefix.size()) : std::string();
    const auto hash = rest.find('#');
    if (hash != std::string::npos) rest.resize(hash);
    if (rest.empty() || rest.front() != '/') rest = "/" + rest;
    return rest;
}
} // namespace

struct PosixTlsHopTransport::Impl {
    SSL_CTX* ctx = nullptr;
    SSL* ssl = nullptr;
    int fd = -1;
    bool ctx_ready = false;
    bool hop_open = false;
    std::vector<std::uint8_t> raw;      // decrypted, not yet consumed body bytes
    std::size_t off = 0;
    enum class Body { None, Length, Chunked, Close } body = Body::None;
    std::uint64_t remaining = 0;        // Length: bytes left; Chunked: bytes left in chunk
    enum class Chunk { Size, Data, DataEnd, Trailer, Done } chunk = Chunk::Size;
    int trailer_lines = 0;
    bool finished = false;

    void reset_hop() {
        if (ssl) { SSL_set_quiet_shutdown(ssl, 1); SSL_shutdown(ssl); SSL_free(ssl); ssl = nullptr; }
        if (fd >= 0) { ::close(fd); fd = -1; }
        raw.clear(); off = 0; body = Body::None; remaining = 0; chunk = Chunk::Size;
        trailer_lines = 0; finished = false; hop_open = false;
    }
    ~Impl() { reset_hop(); if (ctx) SSL_CTX_free(ctx); }
};

PosixTlsHopTransport::PosixTlsHopTransport(const salix::datapacket::IMonotonicClock& clock,
                                           const std::atomic<bool>& cancelled, TlsTransportConfig config)
    : impl_(std::make_unique<Impl>()), clock_(clock), cancelled_(cancelled), config_(std::move(config)) {
    impl_->ctx = SSL_CTX_new(TLS_client_method());
    if (!impl_->ctx) return;
    SSL_CTX_set_min_proto_version(impl_->ctx, TLS1_2_VERSION);
    SSL_CTX_set_verify(impl_->ctx, SSL_VERIFY_PEER, nullptr);
    SSL_CTX_set_session_cache_mode(impl_->ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_options(impl_->ctx, SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);
    const bool loaded = config_.ca_file.empty()
        ? SSL_CTX_set_default_verify_paths(impl_->ctx) == 1
        : SSL_CTX_load_verify_locations(impl_->ctx, config_.ca_file.c_str(), nullptr) == 1;
    impl_->ctx_ready = loaded && config_.connect_timeout_ms > 0 && config_.io_timeout_ms > 0 &&
                       config_.total_timeout_ms >= config_.connect_timeout_ms &&
                       config_.max_header_bytes >= 256 && config_.max_header_bytes <= 65536 &&
                       (config_.binding.host.empty() || header_binding_valid(config_.binding));
    ERR_clear_error();
}

PosixTlsHopTransport::~PosixTlsHopTransport() = default;
bool PosixTlsHopTransport::ready() const noexcept { return impl_ && impl_->ctx_ready; }

void PosixTlsHopTransport::arm() {
    armed_ = true;
    deadline_ms_ = clock_.now_ms() + config_.total_timeout_ms;
}

namespace {
enum class Wait { Ready, Timeout, Deadline, Cancelled, Error };
Wait wait_fd(int fd, short events, std::uint64_t op_until, std::uint64_t deadline,
             const salix::datapacket::IMonotonicClock& clock, const std::atomic<bool>& cancelled) {
    for (;;) {
        if (cancelled.load()) return Wait::Cancelled;
        const std::uint64_t now = clock.now_ms();
        if (now >= deadline) return Wait::Deadline;
        if (now >= op_until) return Wait::Timeout;
        const std::uint64_t limit = std::min(op_until, deadline) - now;
        pollfd p{fd, events, 0};
        const int r = ::poll(&p, 1, static_cast<int>(std::min(limit, SliceMs)));
        if (r > 0) return Wait::Ready;
        if (r < 0 && errno != EINTR) return Wait::Error;
    }
}
TransportFailure from_wait(Wait w, TransportFailure on_timeout) {
    switch (w) {
    case Wait::Cancelled: return TransportFailure::Cancelled;
    case Wait::Deadline: return TransportFailure::DeadlineExceeded;
    case Wait::Timeout: return on_timeout;
    default: return TransportFailure::SocketError;
    }
}
} // namespace

bool PosixTlsHopTransport::open(const HopDial& dial, HopResponse& response) {
    response = HopResponse{};
    failure_ = TransportFailure::None;
    impl_->reset_hop();
    NetHopEvidence ev;
    ev.host = dial.host;
    ev.dialed_ip = dial.address;
    auto fail = [&](TransportFailure f) { failure_ = f; evidence_.push_back(ev); impl_->reset_hop(); return false; };
    if (!ready()) return fail(TransportFailure::Unsupported);
    if (!armed_) arm();
    if (cancelled_.load()) return fail(TransportFailure::Cancelled);
    const std::uint64_t start = clock_.now_ms();
    if (start >= deadline_ms_) return fail(TransportFailure::DeadlineExceeded);
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(config_.port);
    if (dial.host.empty() || dial.address.empty() || inet_pton(AF_INET, dial.address.c_str(), &sa.sin_addr) != 1)
        return fail(TransportFailure::BadDial);

    // --- TCP to exactly the pinned address
    impl_->fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (impl_->fd < 0) return fail(TransportFailure::SocketError);
    const int flags = fcntl(impl_->fd, F_GETFL, 0);
    if (flags < 0 || fcntl(impl_->fd, F_SETFL, flags | O_NONBLOCK) != 0 ||
        fcntl(impl_->fd, F_SETFD, FD_CLOEXEC) != 0) return fail(TransportFailure::SocketError);
    const int one = 1;
    setsockopt(impl_->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    const std::uint64_t connect_until = start + config_.connect_timeout_ms;
    if (::connect(impl_->fd, reinterpret_cast<const sockaddr*>(&sa), sizeof sa) != 0) {
        if (errno != EINPROGRESS) return fail(errno == ECONNREFUSED ? TransportFailure::ConnectRefused : TransportFailure::SocketError);
        const Wait w = wait_fd(impl_->fd, POLLOUT, connect_until, deadline_ms_, clock_, cancelled_);
        if (w != Wait::Ready) return fail(from_wait(w, TransportFailure::ConnectTimeout));
        int err = 0; socklen_t len = sizeof err;
        if (getsockopt(impl_->fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0)
            return fail(err == ECONNREFUSED ? TransportFailure::ConnectRefused : TransportFailure::SocketError);
    }
    sockaddr_in peer{}; socklen_t plen = sizeof peer;
    char ptxt[INET_ADDRSTRLEN] = {};
    if (getpeername(impl_->fd, reinterpret_cast<sockaddr*>(&peer), &plen) != 0 || peer.sin_family != AF_INET ||
        !inet_ntop(AF_INET, &peer.sin_addr, ptxt, sizeof ptxt)) return fail(TransportFailure::SocketError);
    ev.peer_ip = ptxt;
    response.peer_ip = ev.peer_ip;                       // OS-derived socket peer
    ev.connect_ms = clock_.now_ms() - start;
    if (ev.peer_ip != dial.address) {                    // never speak TLS/HTTP to an unpinned peer
        failure_ = TransportFailure::PeerMismatch;
        response.tls_chain_validated = false;
        response.tls_hostname_validated = false;
        evidence_.push_back(ev);
        impl_->hop_open = true;                          // close() releases the socket
        return true;                                     // RedirectingStream classifies PeerMismatch
    }

    // --- TLS: SNI + hostname verification + chain verification by OpenSSL
    impl_->ssl = SSL_new(impl_->ctx);
    if (!impl_->ssl || SSL_set_fd(impl_->ssl, impl_->fd) != 1 ||
        SSL_set_tlsext_host_name(impl_->ssl, dial.host.c_str()) != 1 ||
        SSL_set1_host(impl_->ssl, dial.host.c_str()) != 1) return fail(TransportFailure::TlsHandshakeFailed);
    SSL_set_hostflags(impl_->ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    const std::uint64_t hs_start = clock_.now_ms();
    for (;;) {
        ERR_clear_error();
        const int r = SSL_connect(impl_->ssl);
        if (r == 1) break;
        const int e = SSL_get_error(impl_->ssl, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            const Wait w = wait_fd(impl_->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, connect_until, deadline_ms_, clock_, cancelled_);
            if (w != Wait::Ready) return fail(from_wait(w, TransportFailure::ConnectTimeout));
            continue;
        }
        // Handshake refused. Report the observed TLS facts; NO request is sent.
        const long vr = SSL_get_verify_result(impl_->ssl);
        ev.verify_code = vr;
        ev.verify_text = printable(X509_verify_cert_error_string(vr), 120);
        if (vr == X509_V_ERR_HOSTNAME_MISMATCH) {
            ev.tls_chain_validated = true;  // OpenSSL checks the name after building a valid chain
            failure_ = TransportFailure::TlsNameMismatch;
        } else {
            failure_ = vr != X509_V_OK ? TransportFailure::TlsUntrusted : TransportFailure::TlsHandshakeFailed;
        }
        response.tls_chain_validated = ev.tls_chain_validated;
        response.tls_hostname_validated = false;
        evidence_.push_back(ev);
        impl_->hop_open = true;                            // close() releases the socket
        return true;                                       // RedirectingStream refuses the hop
    }
    ev.handshake_ms = clock_.now_ms() - hs_start;
    X509* cert = SSL_get1_peer_certificate(impl_->ssl);
    const long vr = SSL_get_verify_result(impl_->ssl);
    ev.verify_code = vr;
    ev.verify_text = printable(X509_verify_cert_error_string(vr), 120);
    if (cert) {
        char buf[512];
        if (X509_NAME_oneline(X509_get_subject_name(cert), buf, sizeof buf)) ev.cert_subject = printable(buf, 256);
        if (X509_NAME_oneline(X509_get_issuer_name(cert), buf, sizeof buf)) ev.cert_issuer = printable(buf, 256);
    }
    const bool chain_ok = cert && vr == X509_V_OK;
    const bool name_ok = cert && X509_check_host(cert, dial.host.c_str(), dial.host.size(),
                                                 X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS, nullptr) == 1;
    if (cert) X509_free(cert);
    ev.tls_version = printable(SSL_get_version(impl_->ssl), 32);
    ev.tls_cipher = printable(SSL_get_cipher_name(impl_->ssl), 64);
    ev.tls_chain_validated = chain_ok;
    ev.tls_hostname_validated = name_ok;
    response.tls_chain_validated = chain_ok;
    response.tls_hostname_validated = name_ok;
    response.tls_server_name = name_ok ? dial.host : std::string();
    impl_->hop_open = true;
    if (!chain_ok || !name_ok) {                         // defensive: never send unverified
        failure_ = !chain_ok ? TransportFailure::TlsUntrusted : TransportFailure::TlsNameMismatch;
        evidence_.push_back(ev);
        return true;
    }

    // --- request (only after both TLS checks passed)
    std::string req = "GET " + request_target(dial.url, dial.host) + " HTTP/1.1\r\nHost: " + dial.host +
                      "\r\nUser-Agent: " + config_.user_agent + "\r\nAccept: " + config_.accept +
                      "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
    if (!config_.binding.host.empty() && config_.binding.host == dial.host)
        for (const auto& h : config_.binding.headers) req += h.first + ": " + h.second + "\r\n";
    req += "\r\n";
    std::size_t sent = 0;
    while (sent < req.size()) {
        ERR_clear_error();
        const int r = SSL_write(impl_->ssl, req.data() + sent, static_cast<int>(req.size() - sent));
        if (r > 0) { sent += static_cast<std::size_t>(r); continue; }
        const int e = SSL_get_error(impl_->ssl, r);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            const Wait w = wait_fd(impl_->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT,
                                   clock_.now_ms() + config_.io_timeout_ms, deadline_ms_, clock_, cancelled_);
            if (w != Wait::Ready) return fail(from_wait(w, TransportFailure::SendFailed));
            continue;
        }
        return fail(TransportFailure::SendFailed);
    }
    std::fill(req.begin(), req.end(), '\0');               // best effort: drop credential copy
    ev.request_sent = true;

    // --- response head(s)
    const std::uint64_t head_start = clock_.now_ms();
    std::vector<std::uint8_t>& raw = impl_->raw;
    for (int interim = 0;; ++interim) {
        std::size_t end = std::string::npos;
        for (;;) {
            const std::string_view view(reinterpret_cast<const char*>(raw.data()), raw.size());
            end = view.find("\r\n\r\n");
            if (end != std::string::npos) break;
            if (raw.size() > config_.max_header_bytes) return fail(TransportFailure::HeaderTooLarge);
            std::uint8_t buf[4096];
            ERR_clear_error();
            const int r = SSL_read(impl_->ssl, buf, sizeof buf);
            if (r > 0) { raw.insert(raw.end(), buf, buf + r); continue; }
            const int e = SSL_get_error(impl_->ssl, r);
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                const Wait w = wait_fd(impl_->fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT,
                                       clock_.now_ms() + config_.io_timeout_ms, deadline_ms_, clock_, cancelled_);
                if (w != Wait::Ready) return fail(from_wait(w, TransportFailure::ResponseTimeout));
                continue;
            }
            return fail(TransportFailure::BadResponse);
        }
        if (end + 4 > config_.max_header_bytes) return fail(TransportFailure::HeaderTooLarge);
        const std::string head(reinterpret_cast<const char*>(raw.data()), end);
        raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(end + 4));
        // status line
        const auto eol = head.find("\r\n");
        const std::string status_line = head.substr(0, eol);
        if (status_line.size() < 12 || (status_line.compare(0, 9, "HTTP/1.1 ") != 0 && status_line.compare(0, 9, "HTTP/1.0 ") != 0) ||
            !std::isdigit(static_cast<unsigned char>(status_line[9])) || !std::isdigit(static_cast<unsigned char>(status_line[10])) ||
            !std::isdigit(static_cast<unsigned char>(status_line[11])) || (status_line.size() > 12 && status_line[12] != ' '))
            return fail(TransportFailure::BadResponse);
        const unsigned status = static_cast<unsigned>((status_line[9] - '0') * 100 + (status_line[10] - '0') * 10 + (status_line[11] - '0'));
        if (status < 100 || status > 599) return fail(TransportFailure::BadResponse);
        if (status < 200) {                                  // interim response: next head
            if (interim >= MaxInterimResponses) return fail(TransportFailure::BadResponse);
            continue;
        }
        // headers
        bool chunked = false, has_len = false, te_seen = false;
        std::uint64_t len = 0;
        std::size_t count = 0, pos = eol == std::string::npos ? head.size() : eol + 2;
        while (pos < head.size()) {
            auto next = head.find("\r\n", pos);
            if (next == std::string::npos) next = head.size();
            const std::string_view line(head.data() + pos, next - pos);
            pos = next + 2;
            if (line.empty()) continue;
            if (++count > MaxHeaders || line.size() > MaxLineBytes) return fail(TransportFailure::HeaderTooLarge);
            if (line.front() == ' ' || line.front() == '\t') return fail(TransportFailure::BadResponse);   // obs-fold
            const auto colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) return fail(TransportFailure::BadResponse);
            const std::string name = lower(line.substr(0, colon));
            for (const char c : name) if (c == ' ' || c == '\t') return fail(TransportFailure::BadResponse);
            const std::string_view value = trim(line.substr(colon + 1));
            if (name == "location") {
                if (response.locations.size() >= salix::datapacket::MaxHopLocations) return fail(TransportFailure::BadResponse);
                response.locations.emplace_back(value);
            } else if (name == "content-type") {
                const auto semi = value.find(';');
                const std::string mime = lower(trim(value.substr(0, semi)));
                if (!mime_token(mime)) return fail(TransportFailure::BadResponse);
                if (!response.mime.empty() && response.mime != mime) return fail(TransportFailure::BadResponse);
                response.mime = mime;
                if (semi != std::string_view::npos) {
                    const std::string params = lower(value.substr(semi + 1));
                    const auto cs = params.find("charset=");
                    if (cs != std::string::npos) {
                        std::string c = params.substr(cs + 8);
                        const auto stop = c.find(';'); if (stop != std::string::npos) c.resize(stop);
                        c = std::string(trim(c));
                        if (!c.empty() && c.front() == '"') c.erase(0, 1);
                        if (!c.empty() && c.back() == '"') c.pop_back();
                        ev.charset = printable(c, 32);
                    }
                }
            } else if (name == "content-length") {
                if (value.empty() || value.size() > 15) return fail(TransportFailure::AmbiguousLength);
                std::uint64_t v = 0;
                for (const char c : value) { if (c < '0' || c > '9') return fail(TransportFailure::AmbiguousLength); v = v * 10 + static_cast<unsigned>(c - '0'); }
                if (has_len && v != len) return fail(TransportFailure::AmbiguousLength);
                has_len = true; len = v;
            } else if (name == "transfer-encoding") {
                if (te_seen || lower(value) != "chunked") return fail(TransportFailure::UnsupportedEncoding);
                te_seen = chunked = true;
            } else if (name == "content-encoding") {
                if (lower(value) != "identity") return fail(TransportFailure::UnsupportedEncoding);
            }
        }
        if (chunked && has_len) return fail(TransportFailure::AmbiguousLength);
        response.status = static_cast<std::uint16_t>(status);
        response.has_declared_length = has_len;
        response.declared_length = len;
        impl_->body = chunked ? Impl::Body::Chunked : has_len ? Impl::Body::Length : Impl::Body::Close;
        impl_->remaining = has_len ? len : 0;
        ev.status = status; ev.mime = response.mime; ev.chunked = chunked; ev.has_length = has_len; ev.length = len;
        ev.headers_ms = clock_.now_ms() - head_start;
        break;
    }
    impl_->off = 0;
    evidence_.push_back(ev);
    return true;
}

StreamRead PosixTlsHopTransport::read(std::uint8_t* buffer, std::size_t capacity) {
    StreamRead out;                                         // Failed by default
    Impl& m = *impl_;
    if (!m.hop_open || !m.ssl || failure_ != TransportFailure::None || capacity == 0) return out;
    auto failed = [&](TransportFailure f) { failure_ = f; return StreamRead{}; };
    // Pull more decrypted bytes into m.raw. 1 = data, 0 = clean TLS close, -1 = failure (failure_ set).
    auto pull = [&]() -> int {
        if (m.off > 0 && m.off == m.raw.size()) { m.raw.clear(); m.off = 0; }
        std::uint8_t buf[8192];
        for (;;) {
            ERR_clear_error();
            const int r = SSL_read(m.ssl, buf, sizeof buf);
            if (r > 0) { m.raw.insert(m.raw.end(), buf, buf + r); return 1; }
            const int e = SSL_get_error(m.ssl, r);
            if (e == SSL_ERROR_ZERO_RETURN) return 0;
            if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                const Wait w = wait_fd(m.fd, e == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT,
                                       clock_.now_ms() + config_.io_timeout_ms, deadline_ms_, clock_, cancelled_);
                if (w != Wait::Ready) { failure_ = from_wait(w, TransportFailure::ResponseTimeout); return -1; }
                continue;
            }
            // Unexpected EOF without close_notify (or another error): never treated as completion.
            failure_ = TransportFailure::Truncated;
            return -1;
        }
    };
    auto avail = [&]() { return m.raw.size() - m.off; };
    if (cancelled_.load()) return failed(TransportFailure::Cancelled);
    if (clock_.now_ms() >= deadline_ms_) return failed(TransportFailure::DeadlineExceeded);
    switch (m.body) {
    case Impl::Body::None: return out;
    case Impl::Body::Length:
    case Impl::Body::Close: {
        if (m.body == Impl::Body::Length && m.remaining == 0) { out.state = StreamState::EndOfStream; return out; }
        if (avail() == 0) {
            const int p = pull();
            if (p < 0) return out;
            if (p == 0) {
                if (m.body == Impl::Body::Length) return failed(TransportFailure::Truncated);
                out.state = StreamState::EndOfStream; return out;
            }
        }
        std::size_t n = std::min(capacity, avail());
        if (m.body == Impl::Body::Length) n = static_cast<std::size_t>(std::min<std::uint64_t>(n, m.remaining));
        std::memcpy(buffer, m.raw.data() + m.off, n);
        m.off += n;
        if (m.body == Impl::Body::Length) m.remaining -= n;
        out.state = StreamState::Data; out.count = n;
        return out;
    }
    case Impl::Body::Chunked:
        for (int guard = 0; guard < 100000; ++guard) {
            if (m.chunk == Impl::Chunk::Done) { out.state = StreamState::EndOfStream; return out; }
            if (m.chunk == Impl::Chunk::Data) {
                if (avail() == 0) { const int p = pull(); if (p < 0) return out; if (p == 0) return failed(TransportFailure::Truncated); }
                const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>({static_cast<std::uint64_t>(capacity), static_cast<std::uint64_t>(avail()), m.remaining}));
                std::memcpy(buffer, m.raw.data() + m.off, n);
                m.off += n; m.remaining -= n;
                if (m.remaining == 0) m.chunk = Impl::Chunk::DataEnd;
                out.state = StreamState::Data; out.count = n;
                return out;
            }
            // Line-oriented states: need a full CRLF-terminated line.
            const std::string_view view(reinterpret_cast<const char*>(m.raw.data()) + m.off, avail());
            const auto crlf = view.find("\r\n");
            if (crlf == std::string_view::npos) {
                if (avail() > MaxChunkLine) return failed(TransportFailure::BadResponse);
                const int p = pull(); if (p < 0) return out; if (p == 0) return failed(TransportFailure::Truncated);
                continue;
            }
            const std::string_view line = view.substr(0, crlf);
            m.off += crlf + 2;
            if (m.chunk == Impl::Chunk::DataEnd) {
                if (!line.empty()) return failed(TransportFailure::BadResponse);
                m.chunk = Impl::Chunk::Size;
            } else if (m.chunk == Impl::Chunk::Size) {
                const std::string_view hex = trim(line.substr(0, line.find(';')));
                if (hex.empty() || hex.size() > 8) return failed(TransportFailure::BadResponse);
                std::uint64_t v = 0;
                for (const char c : hex) {
                    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                    if (d < 0) return failed(TransportFailure::BadResponse);
                    v = v * 16 + static_cast<unsigned>(d);
                }
                if (v == 0) m.chunk = Impl::Chunk::Trailer;
                else { m.remaining = v; m.chunk = Impl::Chunk::Data; }
            } else {                                         // Trailer
                if (line.empty()) { m.chunk = Impl::Chunk::Done; continue; }
                if (++m.trailer_lines > 32) return failed(TransportFailure::BadResponse);
            }
        }
        return failed(TransportFailure::BadResponse);
    }
    return out;
}

void PosixTlsHopTransport::close() {
    impl_->reset_hop();
}
} // namespace nanshe::net
