// Scripted DNS and in-memory HTTPS hops for research tests and the synthetic extension
// fixture. TEST ONLY: never linked into an operator binary.
#pragma once
#include <net/LiveFetcher.h>
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>
namespace nanshe::research_test {
using namespace salix::datapacket;
using namespace nanshe;
struct Served {
    std::uint16_t status = 200;
    std::string mime = "text/html";
    std::string body;
    std::vector<std::string> locations;
    std::string peer_override;
    bool tls_ok = true;
    std::size_t declared_extra = 0;      // declare a larger length than body (oversize tests)
};
struct World {
    std::map<std::string, std::vector<std::string>> dns;      // host -> answers
    std::map<std::string, Served> pages;                      // canonical URL -> response
    int resolves = 0, opens = 0, closes = 0;
    std::vector<net::HeaderBinding> bindings_seen;            // binding passed per fetch
    std::vector<std::string> dialed;
    std::function<void()> on_read;
};
class ScriptedResolver final : public IResolver {
public:
    explicit ScriptedResolver(World& w) : w_(w) {}
    ResolveStatus resolve(const std::string& host, ResolverAnswer& out) override {
        ++w_.resolves;
        out = ResolverAnswer{};
        auto it = w_.dns.find(host);
        if (it == w_.dns.end()) return ResolveStatus::NotFound;
        out.addresses = it->second;
        return ResolveStatus::Ok;
    }
private:
    World& w_;
};
class ScriptedTransport final : public net::INativeHopTransport {
public:
    explicit ScriptedTransport(World& w) : w_(w) {}
    void arm() override {}
    net::TransportFailure last_failure() const noexcept override { return net::TransportFailure::None; }
    const std::vector<net::NetHopEvidence>& evidence() const noexcept override { return ev_; }
    bool ready() const noexcept override { return true; }
    bool open(const HopDial& dial, HopResponse& r) override {
        ++w_.opens;
        w_.dialed.push_back(dial.address);
        auto it = w_.pages.find(dial.url);
        if (it == w_.pages.end()) { r = HopResponse{}; r.peer_ip = dial.address; r.tls_chain_validated = r.tls_hostname_validated = true; r.tls_server_name = dial.host; r.status = 404; r.mime = "text/html"; body_.clear(); pos_ = 0; return true; }
        const Served& s = it->second;
        r = HopResponse{};
        r.peer_ip = s.peer_override.empty() ? dial.address : s.peer_override;
        r.tls_chain_validated = r.tls_hostname_validated = s.tls_ok;
        r.tls_server_name = dial.host;
        r.status = s.status;
        r.locations = s.locations;
        r.mime = s.mime;
        r.has_declared_length = true;
        r.declared_length = s.body.size() + s.declared_extra;
        body_ = s.body; pos_ = 0;
        net::NetHopEvidence e; e.host = dial.host; e.dialed_ip = dial.address; e.peer_ip = r.peer_ip; e.status = s.status;
        ev_.push_back(e);
        return true;
    }
    StreamRead read(std::uint8_t* buf, std::size_t cap) override {
        StreamRead sr;
        if (pos_ >= body_.size()) { sr.state = StreamState::EndOfStream; return sr; }
        if (w_.on_read) w_.on_read();
        const std::size_t n = std::min<std::size_t>({cap, body_.size() - pos_, 4096});
        std::memcpy(buf, body_.data() + pos_, n);
        pos_ += n; sr.state = StreamState::Data; sr.count = n;
        return sr;
    }
    void close() override { ++w_.closes; }
private:
    World& w_;
    std::string body_;
    std::size_t pos_ = 0;
    std::vector<net::NetHopEvidence> ev_;
};
} // namespace nanshe::research_test
