// See WinHttpHopTransport.h. NOT compiled in the portable sandbox: owner-native MSVC required.
#include <net/WinHttpHopTransport.h>
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

using namespace salix::datapacket;
namespace nanshe::net {
namespace {
std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}
std::string narrow(const wchar_t* w, std::size_t max_bytes = 512) {
    if (!w) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string s(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    std::string out;
    for (const char c : s) { if (out.size() >= max_bytes) break; out.push_back(static_cast<unsigned char>(c) < 0x20 ? ' ' : c); }
    return out;
}
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}
// Path + query of a DataPacket canonical https URL ("https://host/path?q").
std::string target_of(const std::string& url) {
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos) return "/";
    const std::size_t slash = url.find('/', scheme + 3);
    const std::size_t q = url.find('?', scheme + 3);
    if (slash == std::string::npos && q == std::string::npos) return "/";
    if (slash == std::string::npos || (q != std::string::npos && q < slash)) return "/" + url.substr(q);
    return url.substr(slash);
}
DWORD clamp_ms(std::uint64_t v) { return static_cast<DWORD>(std::min<std::uint64_t>(v, 0x7fffffffu)); }
} // namespace

struct WinHttpHopTransport::Impl {
    HINTERNET session = nullptr;
    HINTERNET connect = nullptr;
    HINTERNET request = nullptr;
    bool session_ok = false;
    std::mutex m;                       // guards request handle closure
    std::condition_variable cv;
    std::thread watchdog;
    bool stop = false;
    bool kill = false;                  // close the request now (peer mismatch)
    std::atomic<bool> aborted{false};
    std::atomic<int> abort_reason{0};   // 1 deadline, 2 cancel, 3 peer mismatch
    std::string pin;                    // DataPacket pin for this hop
    std::string peer;                   // WinHTTP-reported connected address
    std::atomic<bool> peer_seen{false};
    DWORD secure_flags = 0;
    std::uint64_t declared_remaining = 0;
    bool has_length = false;
    bool body_done = false;

    void close_request_locked() {
        if (request) { WinHttpCloseHandle(request); request = nullptr; }
    }
    void close_all() {
        stop_watchdog();
        std::lock_guard<std::mutex> g(m);
        close_request_locked();
        if (connect) { WinHttpCloseHandle(connect); connect = nullptr; }
    }
    void stop_watchdog() {
        { std::lock_guard<std::mutex> g(m); stop = true; }
        cv.notify_all();
        if (watchdog.joinable()) watchdog.join();
        std::lock_guard<std::mutex> g(m);
        stop = false;
        kill = false;
    }
};

namespace {
void CALLBACK status_callback(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
    auto* impl = reinterpret_cast<WinHttpHopTransport::Impl*>(context);
    if (!impl) return;
    // CONNECTING_TO_SERVER fires BEFORE the TCP connect and names the address WinHTTP chose:
    // refusing there means no packet reaches an unpinned address. CONNECTED re-checks.
    if ((status == WINHTTP_CALLBACK_STATUS_CONNECTING_TO_SERVER || status == WINHTTP_CALLBACK_STATUS_CONNECTED_TO_SERVER) &&
        info && length > 0) {
        impl->peer = narrow(static_cast<const wchar_t*>(info), 64);
        impl->peer_seen.store(true);
        if (impl->peer != impl->pin) {
            impl->abort_reason.store(3);
            { std::lock_guard<std::mutex> g(impl->m); impl->kill = true; }
            impl->cv.notify_all();
            // Give the watchdog a bounded moment to close the handle before WinHTTP proceeds.
            for (int i = 0; i < 20 && !impl->aborted.load(); ++i) Sleep(5);
        }
    } else if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE && info && length >= sizeof(DWORD)) {
        impl->secure_flags = *static_cast<const DWORD*>(info);
    }
}
} // namespace

WinHttpHopTransport::WinHttpHopTransport(const IMonotonicClock& clock, const std::atomic<bool>& cancelled,
                                         WinHttpTransportConfig config)
    : impl_(std::make_unique<Impl>()), clock_(clock), cancelled_(cancelled), config_(std::move(config)) {
    const std::wstring ua = widen(config_.user_agent);
    impl_->session = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!impl_->session) return;
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD max_header = static_cast<DWORD>(config_.max_header_bytes);
    bool ok = WinHttpSetOption(impl_->session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols) &&
              WinHttpSetOption(impl_->session, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect) &&
              WinHttpSetOption(impl_->session, WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, &max_header, sizeof max_header) &&
              WinHttpSetTimeouts(impl_->session, static_cast<int>(clamp_ms(config_.connect_timeout_ms)), static_cast<int>(clamp_ms(config_.connect_timeout_ms)),
                                 static_cast<int>(clamp_ms(config_.io_timeout_ms)), static_cast<int>(clamp_ms(config_.io_timeout_ms)));
    if (WinHttpSetStatusCallback(impl_->session, status_callback,
                                 WINHTTP_CALLBACK_FLAG_CONNECT_TO_SERVER | WINHTTP_CALLBACK_FLAG_SECURE_FAILURE, 0) ==
        WINHTTP_INVALID_STATUS_CALLBACK) ok = false;
    impl_->session_ok = ok && config_.connect_timeout_ms > 0 && config_.io_timeout_ms > 0 &&
                        config_.total_timeout_ms >= config_.connect_timeout_ms &&
                        (config_.binding.host.empty() || header_binding_valid(config_.binding));
}

WinHttpHopTransport::~WinHttpHopTransport() {
    if (!impl_) return;
    impl_->close_all();
    if (impl_->session) WinHttpCloseHandle(impl_->session);
}

bool WinHttpHopTransport::ready() const noexcept { return impl_ && impl_->session_ok; }

void WinHttpHopTransport::arm() {
    armed_ = true;
    deadline_ms_ = clock_.now_ms() + config_.total_timeout_ms;
}

bool WinHttpHopTransport::open(const HopDial& dial, HopResponse& response) {
    response = HopResponse{};
    failure_ = TransportFailure::None;
    impl_->close_all();
    impl_->aborted.store(false);
    impl_->abort_reason.store(0);
    impl_->peer.clear();
    impl_->peer_seen.store(false);
    impl_->secure_flags = 0;
    impl_->body_done = false;
    NetHopEvidence ev;
    ev.host = dial.host;
    ev.dialed_ip = dial.address;
    auto fail = [&](TransportFailure f) {
        failure_ = f;
        ev.peer_ip = impl_->peer;
        evidence_.push_back(ev);
        impl_->close_all();
        return false;
    };
    if (!ready()) return fail(TransportFailure::Unsupported);
    if (!armed_) arm();
    if (cancelled_.load()) return fail(TransportFailure::Cancelled);
    const std::uint64_t start = clock_.now_ms();
    if (start >= deadline_ms_ || dial.host.empty() || dial.address.empty()) return fail(start >= deadline_ms_ ? TransportFailure::DeadlineExceeded : TransportFailure::BadDial);
    impl_->pin = dial.address;
    const std::wstring host = widen(dial.host);
    const std::wstring path = widen(target_of(dial.url));
    if (host.empty() || path.empty()) return fail(TransportFailure::BadDial);
    impl_->connect = WinHttpConnect(impl_->session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!impl_->connect) return fail(TransportFailure::SocketError);
    {
        std::lock_guard<std::mutex> g(impl_->m);
        impl_->request = WinHttpOpenRequest(impl_->connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE);
    }
    HINTERNET req = impl_->request;
    if (!req) return fail(TransportFailure::SocketError);
    DWORD features = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_KEEP_ALIVE;
    DWORD autologon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    if (!WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &features, sizeof features) ||
        !WinHttpSetOption(req, WINHTTP_OPTION_AUTOLOGON_POLICY, &autologon, sizeof autologon)) return fail(TransportFailure::SocketError);
    std::string headers = "Accept: " + config_.accept + "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
    if (!config_.binding.host.empty() && lower(config_.binding.host) == lower(dial.host))
        for (const auto& h : config_.binding.headers) headers += h.first + ": " + h.second + "\r\n";
    std::wstring wheaders = widen(headers);
    std::fill(headers.begin(), headers.end(), '\0');

    // Watchdog: deadline, cancellation and peer-mismatch kill all close the request handle.
    impl_->watchdog = std::thread([this] {
        std::unique_lock<std::mutex> lk(impl_->m);
        while (!impl_->stop) {
            if (impl_->kill) { impl_->close_request_locked(); impl_->aborted.store(true); return; }
            if (cancelled_.load()) { impl_->abort_reason.store(2); impl_->close_request_locked(); impl_->aborted.store(true); return; }
            if (clock_.now_ms() >= deadline_ms_) { impl_->abort_reason.store(1); impl_->close_request_locked(); impl_->aborted.store(true); return; }
            impl_->cv.wait_for(lk, std::chrono::milliseconds(50));
        }
    });

    const BOOL sent = WinHttpSendRequest(req, wheaders.c_str(), static_cast<DWORD>(wheaders.size()), WINHTTP_NO_REQUEST_DATA, 0, 0,
                                         reinterpret_cast<DWORD_PTR>(impl_.get()));
    std::fill(wheaders.begin(), wheaders.end(), L'\0');
    const DWORD send_error = sent ? 0 : GetLastError();
    ev.peer_ip = impl_->peer;
    response.peer_ip = impl_->peer;
    ev.connect_ms = clock_.now_ms() - start;
    auto aborted_failure = [&]() {
        switch (impl_->abort_reason.load()) {
        case 1: return TransportFailure::DeadlineExceeded;
        case 2: return TransportFailure::Cancelled;
        case 3: return TransportFailure::PeerMismatch;
        default: return TransportFailure::SocketError;
        }
    };
    if (impl_->abort_reason.load() == 3 || (impl_->peer_seen.load() && impl_->peer != dial.address)) {
        failure_ = TransportFailure::PeerMismatch;
        evidence_.push_back(ev);
        impl_->close_all();
        return true;                                    // RedirectingStream classifies the mismatch
    }
    if (!sent) {
        if (impl_->aborted.load()) return fail(aborted_failure());
        if (send_error == ERROR_WINHTTP_SECURE_FAILURE) {
            const DWORD f = impl_->secure_flags;
            ev.verify_code = static_cast<long>(f);
            if (f & WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CN) {
                ev.tls_chain_validated = (f & ~WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CN) == 0;
                ev.verify_text = "certificate name does not match host";
                failure_ = TransportFailure::TlsNameMismatch;
            } else {
                ev.verify_text = "certificate chain not trusted, expired or revoked";
                failure_ = TransportFailure::TlsUntrusted;
            }
            response.tls_chain_validated = ev.tls_chain_validated;
            response.tls_hostname_validated = false;
            evidence_.push_back(ev);
            impl_->close_all();
            return true;                                // no request was sent; the stream refuses the hop
        }
        if (send_error == ERROR_WINHTTP_TIMEOUT) return fail(TransportFailure::ConnectTimeout);
        if (send_error == ERROR_WINHTTP_CANNOT_CONNECT) return fail(TransportFailure::ConnectRefused);
        if (send_error == ERROR_WINHTTP_NAME_NOT_RESOLVED) return fail(TransportFailure::ResolverFailed);
        return fail(TransportFailure::SendFailed);
    }
    // WinHTTP validated the chain and the name during the handshake (no ignore flags set).
    ev.tls_chain_validated = true;
    ev.tls_hostname_validated = true;
    ev.request_sent = true;
    response.tls_chain_validated = true;
    response.tls_hostname_validated = true;
    response.tls_server_name = dial.host;
    {
        WINHTTP_CERTIFICATE_INFO ci{};
        DWORD sz = sizeof ci;
        if (WinHttpQueryOption(req, WINHTTP_OPTION_SECURITY_CERTIFICATE_STRUCT, &ci, &sz)) {
            ev.cert_subject = narrow(ci.lpszSubjectInfo, 256);
            ev.cert_issuer = narrow(ci.lpszIssuerInfo, 256);
            if (ci.lpszSubjectInfo) LocalFree(ci.lpszSubjectInfo);
            if (ci.lpszIssuerInfo) LocalFree(ci.lpszIssuerInfo);
            if (ci.lpszProtocolName) LocalFree(ci.lpszProtocolName);
            if (ci.lpszSignatureAlgName) LocalFree(ci.lpszSignatureAlgName);
            if (ci.lpszEncryptionAlgName) LocalFree(ci.lpszEncryptionAlgName);
        }
    }
    if (!WinHttpReceiveResponse(req, nullptr)) {
        if (impl_->aborted.load()) return fail(aborted_failure());
        const DWORD e = GetLastError();
        if (e == ERROR_WINHTTP_TIMEOUT) return fail(TransportFailure::ResponseTimeout);
        if (e == ERROR_WINHTTP_HEADER_SIZE_OVERFLOW) return fail(TransportFailure::HeaderTooLarge);
        return fail(TransportFailure::BadResponse);
    }
    DWORD status = 0, ssz = sizeof status;
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz,
                             WINHTTP_NO_HEADER_INDEX) || status < 100 || status > 999) return fail(TransportFailure::BadResponse);
    auto query = [&](DWORD info, DWORD* index, std::string& out) -> bool {
        DWORD bytes = 0;
        WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &bytes, index);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0 || bytes > 16384) return false;
        std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1, L'\0');
        if (!WinHttpQueryHeaders(req, info, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &bytes, index)) return false;
        out = narrow(buf.data(), 4096);
        return true;
    };
    std::string value;
    std::string ctype;
    if (query(WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_NO_HEADER_INDEX, ctype)) {
        const std::size_t semi = ctype.find(';');
        response.mime = lower(trim(ctype.substr(0, semi)));
        if (semi != std::string::npos) {
            const std::string params = lower(ctype.substr(semi + 1));
            const std::size_t cs = params.find("charset=");
            if (cs != std::string::npos) {
                std::string c = trim(params.substr(cs + 8));
                c = c.substr(0, c.find(';'));
                if (!c.empty() && c.front() == '"') c = c.substr(1, c.find('"', 1) == std::string::npos ? std::string::npos : c.find('"', 1) - 1);
                ev.charset = c;
            }
        }
    }
    if (query(WINHTTP_QUERY_CONTENT_ENCODING, WINHTTP_NO_HEADER_INDEX, value) && lower(trim(value)) != "identity" && !trim(value).empty())
        return fail(TransportFailure::UnsupportedEncoding);
    std::string te;
    const bool chunked = query(WINHTTP_QUERY_TRANSFER_ENCODING, WINHTTP_NO_HEADER_INDEX, te);
    if (chunked && lower(trim(te)) != "chunked") return fail(TransportFailure::UnsupportedEncoding);
    // Every Content-Length header must agree; none together with chunked framing.
    bool have_len = false;
    std::uint64_t len = 0;
    for (DWORD idx = 0; idx < 8;) {
        DWORD before = idx;
        if (!query(WINHTTP_QUERY_CONTENT_LENGTH, &idx, value)) break;
        const std::string v = trim(value);
        if (v.empty() || v.size() > 19 || v.find_first_not_of("0123456789") != std::string::npos) return fail(TransportFailure::BadResponse);
        const std::uint64_t n = std::stoull(v);
        if (have_len && n != len) return fail(TransportFailure::AmbiguousLength);
        have_len = true; len = n;
        if (idx == before) break;
    }
    if (have_len && chunked) return fail(TransportFailure::AmbiguousLength);
    for (DWORD idx = 0; idx < MaxHopLocations;) {
        DWORD before = idx;
        if (!query(WINHTTP_QUERY_LOCATION, &idx, value)) break;
        response.locations.push_back(value);
        if (idx == before) break;
    }
    response.status = static_cast<std::uint16_t>(status);
    response.has_declared_length = have_len;
    response.declared_length = len;
    impl_->has_length = have_len;
    impl_->declared_remaining = len;
    ev.status = response.status;
    ev.mime = response.mime;
    ev.chunked = chunked;
    ev.has_length = have_len;
    ev.length = len;
    evidence_.push_back(ev);
    return true;
}

StreamRead WinHttpHopTransport::read(std::uint8_t* buffer, std::size_t capacity) {
    StreamRead r;
    HINTERNET req = impl_->request;
    if (!req || capacity == 0) {
        failure_ = !impl_->aborted.load() ? TransportFailure::ReadFailed
                   : impl_->abort_reason.load() == 2 ? TransportFailure::Cancelled : TransportFailure::DeadlineExceeded;
        return r;
    }
    if (impl_->body_done) { r.state = StreamState::EndOfStream; return r; }
    if (cancelled_.load()) { failure_ = TransportFailure::Cancelled; return r; }
    if (clock_.now_ms() >= deadline_ms_) { failure_ = TransportFailure::DeadlineExceeded; return r; }
    DWORD got = 0;
    const DWORD want = static_cast<DWORD>(std::min<std::size_t>(capacity, 65536));
    if (!WinHttpReadData(req, buffer, want, &got)) {
        if (impl_->aborted.load()) {
            const int why = impl_->abort_reason.load();
            failure_ = why == 2 ? TransportFailure::Cancelled : TransportFailure::DeadlineExceeded;
        } else {
            failure_ = GetLastError() == ERROR_WINHTTP_TIMEOUT ? TransportFailure::ResponseTimeout : TransportFailure::ReadFailed;
        }
        return r;
    }
    if (got == 0) {
        if (impl_->has_length && impl_->declared_remaining != 0) { failure_ = TransportFailure::Truncated; return r; }
        impl_->body_done = true;
        r.state = StreamState::EndOfStream;
        return r;
    }
    if (impl_->has_length) {
        if (got > impl_->declared_remaining) { failure_ = TransportFailure::BadResponse; return r; }
        impl_->declared_remaining -= got;
    }
    r.state = StreamState::Data;
    r.count = got;
    return r;
}

void WinHttpHopTransport::close() {
    impl_->close_all();
}
} // namespace nanshe::net
