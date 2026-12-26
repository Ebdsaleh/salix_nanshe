// M01 REAL transport tests (POSIX): the production PosixTlsHopTransport talks real TCP + TLS
// (OpenSSL) to an in-process loopback TLS server whose CA and leaf certificates are generated
// at runtime (nothing committed, nothing trusted system-wide). The port override and the
// explicit CA file are the test seams; the production composition never sets either, and its
// DNS policy refuses loopback, so these tests exercise the transport and the driver directly.
// They prove local socket/TLS/framing/deadline behaviour; they are NOT internet access.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/MonotonicClock.h>
#include <net/LiveFetcher.h>
#include <net/PosixTlsHopTransport.h>
#include <net/SystemResolver.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
using namespace salix::datapacket;
using namespace nanshe::net;

namespace {
const char* kHost = "loopback.nanshe-test.net";
long g_serial = 1;

void add_ext(X509* x, X509V3_CTX* ctx, int nid, const char* value) {
    X509_EXTENSION* e = X509V3_EXT_conf_nid(nullptr, ctx, nid, value);
    if (e) { X509_add_ext(x, e, -1); X509_EXTENSION_free(e); }
}
X509* make_cert(EVP_PKEY* key, EVP_PKEY* issuer_key, X509* issuer, const char* cn, bool ca) {
    X509* x = X509_new();
    X509_set_version(x, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x), g_serial++);
    X509_gmtime_adj(X509_getm_notBefore(x), -3600);
    X509_gmtime_adj(X509_getm_notAfter(x), 86400);
    X509_set_pubkey(x, key);
    X509_NAME* n = X509_get_subject_name(x);
    X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(cn), -1, -1, 0);
    X509_set_issuer_name(x, issuer ? X509_get_subject_name(issuer) : n);
    X509V3_CTX ctx;
    X509V3_set_ctx_nodb(&ctx);
    X509V3_set_ctx(&ctx, issuer ? issuer : x, x, nullptr, nullptr, 0);
    add_ext(x, &ctx, NID_basic_constraints, ca ? "critical,CA:TRUE" : "critical,CA:FALSE");
    add_ext(x, &ctx, NID_key_usage, ca ? "critical,keyCertSign,cRLSign" : "critical,digitalSignature");
    add_ext(x, &ctx, NID_subject_key_identifier, "hash");
    add_ext(x, &ctx, NID_authority_key_identifier, "keyid:always");
    if (!ca) {
        add_ext(x, &ctx, NID_ext_key_usage, "serverAuth");
        add_ext(x, &ctx, NID_subject_alt_name, (std::string("DNS:") + kHost).c_str());
    }
    X509_sign(x, issuer_key ? issuer_key : key, EVP_sha256());
    return x;
}
std::string write_pem(X509* cert, const char* tag) {
    char path[] = "/tmp/nanshe-net-test-XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0) return {};
    FILE* f = fdopen(fd, "w");
    PEM_write_X509(f, cert);
    fclose(f);
    (void)tag;
    return path;
}

struct Pki {
    EVP_PKEY* ca_key = nullptr; X509* ca = nullptr;
    EVP_PKEY* rogue_key = nullptr; X509* rogue = nullptr;
    EVP_PKEY* leaf_key = nullptr; X509* leaf = nullptr;
    std::string ca_pem, rogue_pem;
    Pki() {
        ca_key = EVP_EC_gen("P-256"); ca = make_cert(ca_key, nullptr, nullptr, "Nanshe Test CA (runtime)", true);
        rogue_key = EVP_EC_gen("P-256"); rogue = make_cert(rogue_key, nullptr, nullptr, "Unrelated Test CA (runtime)", true);
        leaf_key = EVP_EC_gen("P-256"); leaf = make_cert(leaf_key, ca_key, ca, kHost, false);
        ca_pem = write_pem(ca, "ca"); rogue_pem = write_pem(rogue, "rogue");
    }
    ~Pki() {
        if (!ca_pem.empty()) std::remove(ca_pem.c_str());
        if (!rogue_pem.empty()) std::remove(rogue_pem.c_str());
        X509_free(ca); X509_free(rogue); X509_free(leaf);
        EVP_PKEY_free(ca_key); EVP_PKEY_free(rogue_key); EVP_PKEY_free(leaf_key);
    }
};
Pki& pki() { static Pki p; return p; }

enum class End { CloseNotify, RawClose };
using Respond = std::function<End(SSL*)>;

// One-connection loopback TLS server.
class Server {
public:
    explicit Server(Respond respond) : respond_(std::move(respond)) {
        ctx_ = SSL_CTX_new(TLS_server_method());
        SSL_CTX_set_min_proto_version(ctx_, TLS1_2_VERSION);
        SSL_CTX_use_certificate(ctx_, pki().leaf);
        SSL_CTX_use_PrivateKey(ctx_, pki().leaf_key);
        lfd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        const int one = 1;
        setsockopt(lfd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK); sa.sin_port = 0;
        ::bind(lfd_, reinterpret_cast<sockaddr*>(&sa), sizeof sa);
        ::listen(lfd_, 4);
        socklen_t len = sizeof sa;
        getsockname(lfd_, reinterpret_cast<sockaddr*>(&sa), &len);
        port_ = ntohs(sa.sin_port);
        thread_ = std::thread([this] { run(); });
    }
    ~Server() {
        if (thread_.joinable()) thread_.join();
        ::close(lfd_);
        SSL_CTX_free(ctx_);
    }
    void join() { if (thread_.joinable()) thread_.join(); }
    std::uint16_t port() const { return port_; }
    bool handshake_ok() const { return handshake_ok_.load(); }
    const std::string& request() const { return request_; }
private:
    void run() {
        timeval tv{5, 0};
        pollfd p{lfd_, POLLIN, 0};
        if (::poll(&p, 1, 5000) != 1) return;
        const int fd = ::accept(lfd_, nullptr, nullptr);
        if (fd < 0) return;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        SSL* ssl = SSL_new(ctx_);
        SSL_set_fd(ssl, fd);
        if (SSL_accept(ssl) == 1) {
            handshake_ok_.store(true);
            char buf[4096];
            while (request_.find("\r\n\r\n") == std::string::npos && request_.size() < 65536) {
                const int n = SSL_read(ssl, buf, sizeof buf);
                if (n <= 0) break;
                request_.append(buf, static_cast<std::size_t>(n));
            }
            if (!request_.empty() && respond_(ssl) == End::CloseNotify) SSL_shutdown(ssl);
        } else {
            // A refusing client aborts the handshake: try to read anything it might still send.
            char buf[256];
            const int n = SSL_read(ssl, buf, sizeof buf);
            if (n > 0) request_.append(buf, static_cast<std::size_t>(n));
        }
        SSL_free(ssl);
        ::close(fd);
    }
    Respond respond_;
    SSL_CTX* ctx_ = nullptr;
    int lfd_ = -1;
    std::uint16_t port_ = 0;
    std::thread thread_;
    std::atomic<bool> handshake_ok_{false};
    std::string request_;
};
void send_all(SSL* ssl, const std::string& s) {
    std::size_t off = 0;
    while (off < s.size()) {
        const int n = SSL_write(ssl, s.data() + off, static_cast<int>(s.size() - off));
        if (n <= 0) return;
        off += static_cast<std::size_t>(n);
    }
}
Respond reply(std::string raw, End end = End::CloseNotify) {
    return [raw, end](SSL* ssl) { send_all(ssl, raw); return end; };
}

struct Client {
    SteadyClock clock;
    std::atomic<bool> cancel{false};
    TlsTransportConfig config;
    std::unique_ptr<PosixTlsHopTransport> t;
    HopResponse response;
    bool opened = false;
    std::string body;
    StreamState end = StreamState::Failed;
    std::uint64_t elapsed_ms = 0;
    Client(std::uint16_t port, std::string ca = pki().ca_pem) {
        config.port = port;
        config.ca_file = std::move(ca);
        config.connect_timeout_ms = 3000;
        config.io_timeout_ms = 3000;
        config.total_timeout_ms = 6000;
    }
    void build() { t = std::make_unique<PosixTlsHopTransport>(clock, cancel, config); }
    void run(const std::string& host = kHost, const std::string& path = "/path") {
        if (!t) build();
        const auto t0 = clock.now_ms();
        HopDial d{std::string("https://") + host + path, host, "127.0.0.1"};
        t->arm();
        opened = t->open(d, response);
        if (opened && response.tls_chain_validated && response.tls_hostname_validated) {
            std::uint8_t buf[1024];
            for (;;) {
                const StreamRead r = t->read(buf, sizeof buf);
                if (r.state != StreamState::Data) { end = r.state; break; }
                body.append(reinterpret_cast<const char*>(buf), r.count);
                if (body.size() > (1u << 22)) break;
            }
        }
        t->close();
        elapsed_ms = clock.now_ms() - t0;
    }
    TransportFailure failure() const { return t->last_failure(); }
    const NetHopEvidence& ev() const { static NetHopEvidence none; return t->evidence().empty() ? none : t->evidence().back(); }
};
std::uint16_t closed_port() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa);
    socklen_t len = sizeof sa;
    getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &len);
    ::close(fd);
    return ntohs(sa.sin_port);
}
const std::string kOk = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: 5\r\n\r\nhello";

// Test-only single-hop stream: drives the REAL transport for BoundedFetchDriver without the
// DNS policy (which refuses loopback). Used only to test the driver's byte ceilings on real I/O.
class DirectStream final : public IConnectionStream {
public:
    DirectStream(PosixTlsHopTransport& t, const IMonotonicClock& c) : t_(t), c_(c) {}
    bool connect(const ManifestItem& item, StreamConnected& info) override {
        HopDial d{item.requested_url, kHost, "127.0.0.1"};
        HopResponse r;
        const auto now = c_.now_ms();
        t_.arm();
        if (!t_.open(d, r) || !r.tls_chain_validated || !r.tls_hostname_validated) return false;
        AttestedHop h;
        h.url = item.requested_url; h.resolved_ips = {"127.0.0.1"}; h.dialed_ip = "127.0.0.1"; h.connected_ip = r.peer_ip;
        h.tls_chain_validated = true; h.tls_hostname_validated = true; h.resolved_at_ms = now; h.dialed_at_ms = now;
        info.hops = {h};
        info.http_status = r.status; info.response_mime = r.mime;
        info.has_declared_length = r.has_declared_length; info.declared_length = r.declared_length;
        return true;
    }
    StreamRead read(std::uint8_t* b, std::size_t n) override { return t_.read(b, n); }
    void close() override { t_.close(); }
private:
    PosixTlsHopTransport& t_;
    const IMonotonicClock& c_;
};
FetchOutcome drive(std::uint16_t port, std::uint32_t cap, FetchEvidence& ev) {
    SteadyClock clock;
    std::atomic<bool> cancel{false};
    TlsTransportConfig cfg; cfg.port = port; cfg.ca_file = pki().ca_pem;
    PosixTlsHopTransport t(clock, cancel, cfg);
    std::vector<std::uint8_t> key(32, 0x5a);
    AttestationSigner signer(key, clock);
    BoundedFetchDriver driver(clock, signer);
    ManifestItem item; item.id = 1; item.requested_url = std::string("https://") + kHost + "/big"; item.expected_mime = "text/html"; item.max_bytes = cap;
    const FetchRequest req{7, 8, item};
    DirectStream s(t, clock);
    return driver.fetch(req, s, cancel, ev);
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    {"tls_ok_content_length", [] {
        Server s(reply(kOk)); Client c(s.port()); c.run(); s.join();
        const auto& e = c.ev();
        const std::string& q = s.request();
        return c.opened && c.response.tls_chain_validated && c.response.tls_hostname_validated && c.response.status == 200 &&
               c.response.mime == "text/html" && c.response.peer_ip == "127.0.0.1" && c.body == "hello" && c.end == StreamState::EndOfStream &&
               e.verify_code == 0 && e.request_sent && (e.tls_version == "TLSv1.3" || e.tls_version == "TLSv1.2") && e.charset == "utf-8" &&
               q.rfind("GET /path HTTP/1.1\r\n", 0) == 0 && q.find("\r\nHost: loopback.nanshe-test.net\r\n") != std::string::npos &&
               q.find("\r\nAccept-Encoding: identity\r\n") != std::string::npos && q.find("\r\nConnection: close\r\n") != std::string::npos; }},
    {"tls_untrusted_ca_sends_no_request", [] {
        Server s(reply(kOk)); Client c(s.port(), pki().rogue_pem); c.run(); s.join();
        return !c.response.tls_chain_validated && !c.response.tls_hostname_validated && c.failure() == TransportFailure::TlsUntrusted &&
               !c.ev().request_sent && s.request().empty() && c.body.empty(); }},
    {"tls_hostname_mismatch_sends_no_request", [] {
        Server s(reply(kOk)); Client c(s.port()); c.run("other.nanshe-test.net"); s.join();
        return c.response.tls_chain_validated == true && !c.response.tls_hostname_validated && c.failure() == TransportFailure::TlsNameMismatch &&
               !c.ev().request_sent && s.request().empty(); }},
    {"chunked_body", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6;ext=1\r\n world\r\n0\r\nX-T: y\r\n\r\n"));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.body == "hello world" && c.end == StreamState::EndOfStream && !c.response.has_declared_length; }},
    {"gzip_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Encoding: gzip\r\nContent-Length: 3\r\n\r\nabc"));
        Client c(s.port()); c.run(); s.join();
        return !c.opened && c.failure() == TransportFailure::UnsupportedEncoding; }},
    {"length_and_chunked_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n0\r\n\r\n"));
        Client c(s.port()); c.run(); s.join();
        return !c.opened && c.failure() == TransportFailure::AmbiguousLength; }},
    {"conflicting_lengths_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 4\r\n\r\nabcd"));
        Client c(s.port()); c.run(); s.join();
        return !c.opened && (c.failure() == TransportFailure::AmbiguousLength || c.failure() == TransportFailure::BadResponse); }},
    {"obs_fold_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n  folded\r\nContent-Length: 1\r\n\r\na"));
        Client c(s.port()); c.run(); s.join();
        return !c.opened && c.failure() == TransportFailure::BadResponse; }},
    {"header_too_large", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nX-Big: " + std::string(20000, 'a') + "\r\nContent-Length: 1\r\n\r\na"));
        Client c(s.port()); c.run(); s.join();
        return !c.opened && c.failure() == TransportFailure::HeaderTooLarge; }},
    {"interim_100_then_200", [] {
        Server s(reply("HTTP/1.1 100 Continue\r\n\r\n" + kOk));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.response.status == 200 && c.body == "hello"; }},
    {"redirect_location_reported", [] {
        Server s(reply("HTTP/1.1 302 Found\r\nLocation: https://loopback.nanshe-test.net/next\r\nContent-Length: 0\r\n\r\n"));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.response.status == 302 && c.response.locations == std::vector<std::string>{"https://loopback.nanshe-test.net/next"}; }},
    {"close_delimited_with_close_notify", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nall of it", End::CloseNotify));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.body == "all of it" && c.end == StreamState::EndOfStream; }},
    {"truncation_without_close_notify_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\npartial", End::RawClose));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.end == StreamState::Failed && c.failure() == TransportFailure::Truncated; }},
    {"short_content_length_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nonly-some", End::CloseNotify));
        Client c(s.port()); c.run(); s.join();
        return c.opened && c.end == StreamState::Failed; }},
    {"response_stall_times_out", [] {
        Server s([](SSL*) { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); return End::RawClose; });
        Client c(s.port()); c.config.io_timeout_ms = 300; c.run(); s.join();
        return !c.opened && c.failure() == TransportFailure::ResponseTimeout && c.elapsed_ms >= 250 && c.elapsed_ms < 1200; }},
    {"total_deadline_bounds_slow_drip", [] {
        Server s([](SSL* ssl) {
            send_all(ssl, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 100\r\n\r\n");
            for (int i = 0; i < 30; ++i) { if (SSL_write(ssl, "x", 1) <= 0) break; std::this_thread::sleep_for(std::chrono::milliseconds(100)); }
            return End::RawClose; });
        Client c(s.port()); c.config.connect_timeout_ms = 500; c.config.io_timeout_ms = 600; c.config.total_timeout_ms = 700; c.run(); s.join();
        return c.opened && c.end == StreamState::Failed && c.failure() == TransportFailure::DeadlineExceeded && c.elapsed_ms < 1100; }},
    {"cancel_interrupts_wait", [] {
        Server s([](SSL*) { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); return End::RawClose; });
        Client c(s.port());
        std::thread canceller([&c] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); c.cancel.store(true); });
        c.run(); canceller.join(); s.join();
        return !c.opened && c.failure() == TransportFailure::Cancelled && c.elapsed_ms < 800; }},
    {"connect_refused", [] {
        Client c(closed_port()); c.run();
        return !c.opened && c.failure() == TransportFailure::ConnectRefused && !c.ev().request_sent; }},
    {"bad_dial_refused", [] {
        Client c(443); c.build();
        HopDial d{"https://loopback.nanshe-test.net/", kHost, "not-an-ip"};
        HopResponse r;
        return !c.t->open(d, r) && c.t->last_failure() == TransportFailure::BadDial; }},
    {"header_binding_scoped_to_host", [] {
        Server s1(reply(kOk)); Client a(s1.port());
        a.config.binding.host = kHost; a.config.binding.headers = {{"X-Api-Key", "k-123"}};
        a.run(); s1.join();
        Server s2(reply(kOk)); Client b(s2.port());
        b.config.binding.host = "api.search.brave.com"; b.config.binding.headers = {{"X-Api-Key", "k-123"}};
        b.run(); s2.join();
        return a.opened && s1.request().find("\r\nX-Api-Key: k-123\r\n") != std::string::npos &&
               b.opened && s2.request().find("X-Api-Key") == std::string::npos; }},
    {"header_binding_validation", [] {
        HeaderBinding ok{"api.search.brave.com", {{"X-Subscription-Token", "abc"}}};
        HeaderBinding crlf{"api.search.brave.com", {{"X-T", "a\r\nHost: evil"}}};
        HeaderBinding framing{"api.search.brave.com", {{"Content-Length", "5"}}};
        HeaderBinding badname{"api.search.brave.com", {{"X T", "a"}}};
        return header_binding_valid(ok) && !header_binding_valid(crlf) && !header_binding_valid(framing) && !header_binding_valid(badname); }},
    {"driver_declared_oversize_refused", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 4096\r\n\r\n" + std::string(4096, 'a')));
        FetchEvidence ev; const auto o = drive(s.port(), 1024, ev); s.join();
        return o == FetchOutcome::Oversized && ev.bytes.empty(); }},
    {"driver_streamed_oversize_refused", [] {
        std::string chunked = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nTransfer-Encoding: chunked\r\n\r\n";
        for (int i = 0; i < 8; ++i) chunked += "200\r\n" + std::string(512, 'b') + "\r\n";
        chunked += "0\r\n\r\n";
        Server s(reply(chunked));
        FetchEvidence ev; const auto o = drive(s.port(), 1024, ev); s.join();
        return o == FetchOutcome::Oversized && ev.bytes.empty(); }},
    {"driver_ok_real_bytes", [] {
        Server s(reply("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 11\r\n\r\nhello world"));
        FetchEvidence ev; const auto o = drive(s.port(), 1024, ev); s.join();
        return o == FetchOutcome::Ok && std::string(ev.bytes.begin(), ev.bytes.end()) == "hello world" &&
               ev.attestation.observed.hops.size() == 1 && ev.attestation.observed.hops[0].connected_ip == "127.0.0.1"; }},
    {"system_resolver_real_os_lookup", [] {
        std::atomic<bool> cancel{false};
        SystemResolver r(2000, cancel);
        ResolverAnswer a;
        const ResolveStatus st = r.resolve("localhost", a);
        bool loop = false;
        for (const auto& x : a.addresses) if (x == "127.0.0.1") loop = true;
        return st == ResolveStatus::Ok && loop; }},
    {"production_fetcher_refuses_loopback_dns", [] {
        // Real composition with a scripted resolver answering loopback: refused before any dial.
        SteadyClock clock;
        auto keys = make_session_attestation(clock);
        OnlineGate gate; gate.enable();
        LiveReadingFetcher f(gate, *keys.signer, clock);
        int dials = 0;
        struct LoopResolver final : IResolver {
            ResolveStatus resolve(const std::string&, ResolverAnswer& out) override { out.addresses = {"127.0.0.1"}; return ResolveStatus::Ok; }
        };
        f.set_factories_for_test([](const std::atomic<bool>&) { return std::make_unique<LoopResolver>(); },
            [&dials](const IMonotonicClock& c, const std::atomic<bool>& x, const TransportSettings& s) { ++dials; return make_platform_transport(c, x, s); });
        ManifestItem item; item.id = 3; item.requested_url = "https://loopback.nanshe-test.net/"; item.expected_mime = "text/html"; item.max_bytes = 1024;
        std::atomic<bool> cancel{false};
        FetchEvidence ev;
        const bool got = f.acquire(FetchRequest{1, 2, item}, cancel, ev);
        const auto d = f.diagnosis(3);
        return !got && d.category == "dns-private-or-special-address" && d.hops.empty(); }},
}; }
} // namespace

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}
