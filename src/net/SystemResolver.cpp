#include <net/SystemResolver.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
namespace nanshe::net {
namespace {
struct Shared {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    int rc = 0;
    std::vector<std::string> addresses;
};
void lookup(std::shared_ptr<Shared> s, std::string host) {
    std::vector<std::string> found;
    int rc = 0;
#if defined(_WIN32)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) rc = -1;
    else {
        ADDRINFOA hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; hints.ai_protocol = IPPROTO_TCP;
        ADDRINFOA* res = nullptr;
        rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
        if (rc == 0) {
            for (ADDRINFOA* p = res; p; p = p->ai_next) {
                if (p->ai_family != AF_INET) continue;
                char buf[INET_ADDRSTRLEN] = {};
                const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
                if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof buf)) found.emplace_back(buf);
            }
            freeaddrinfo(res);
        }
        WSACleanup();
    }
#else
    addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM; hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    if (rc == 0) {
        for (addrinfo* p = res; p; p = p->ai_next) {
            if (p->ai_family != AF_INET) continue;
            char buf[INET_ADDRSTRLEN] = {};
            const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
            if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof buf)) found.emplace_back(buf);
        }
        freeaddrinfo(res);
    }
#endif
    std::vector<std::string> unique;
    for (auto& a : found) if (std::find(unique.begin(), unique.end(), a) == unique.end()) unique.push_back(a);
    std::lock_guard<std::mutex> g(s->m);
    s->rc = rc; s->addresses = std::move(unique); s->done = true;
    s->cv.notify_all();
}
bool not_found(int rc) noexcept {
#if defined(_WIN32)
    return rc == WSAHOST_NOT_FOUND || rc == EAI_NONAME;
#else
    return rc == EAI_NONAME
#ifdef EAI_NODATA
           || rc == EAI_NODATA
#endif
        ;
#endif
}
} // namespace

salix::datapacket::ResolveStatus SystemResolver::resolve(const std::string& host,
                                                         salix::datapacket::ResolverAnswer& out) {
    using salix::datapacket::ResolveStatus;
    out = salix::datapacket::ResolverAnswer{};
    failure_ = TransportFailure::None;
    if (host.empty() || host.size() > 253 || timeout_ms_ == 0) { failure_ = TransportFailure::ResolverFailed; return ResolveStatus::Failed; }
    auto s = std::make_shared<Shared>();
    try { std::thread(lookup, s, host).detach(); }
    catch (...) { failure_ = TransportFailure::ResolverFailed; return ResolveStatus::Failed; }
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms_);
    std::unique_lock<std::mutex> lk(s->m);
    while (!s->done) {
        if (cancelled_.load()) { failure_ = TransportFailure::Cancelled; return ResolveStatus::Failed; }
        const auto now = std::chrono::steady_clock::now();
        if (now >= until) { failure_ = TransportFailure::ResolverTimeout; return ResolveStatus::Failed; }
        s->cv.wait_for(lk, std::min<std::chrono::steady_clock::duration>(until - now, std::chrono::milliseconds(50)));
    }
    if (s->rc != 0) {
        failure_ = not_found(s->rc) ? TransportFailure::ResolverNotFound : TransportFailure::ResolverFailed;
        return not_found(s->rc) ? ResolveStatus::NotFound : ResolveStatus::Failed;
    }
    if (s->addresses.empty()) { failure_ = TransportFailure::ResolverNotFound; return ResolveStatus::NotFound; }
    out.addresses = s->addresses;
    return ResolveStatus::Ok;
}
} // namespace nanshe::net
