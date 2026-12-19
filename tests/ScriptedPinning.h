#pragma once
// Scripted resolver and pinning transport model for tests. No DNS, sockets or TLS.
// The "socket" is a scripted value: results here show what the contract checks do with
// simulated evidence, not that any real socket was pinned.
#include <datapacket/BoundedFetchDriver.h>
#include <datapacket/DnsPinning.h>
#include "TestClock.h"
#include <algorithm>
#include <string>
#include <vector>

struct ScriptedResolver final : salix::datapacket::IResolver {
    std::vector<std::vector<std::string>> script;   // answer set per call; last repeats
    salix::datapacket::ResolveStatus status = salix::datapacket::ResolveStatus::Ok;
    std::size_t calls = 0;
    salix::datapacket::ResolveStatus resolve(const std::string&,
                                             salix::datapacket::ResolverAnswer& out) override {
        const std::size_t index = calls++;
        out = salix::datapacket::ResolverAnswer{};
        if (status != salix::datapacket::ResolveStatus::Ok) return status;
        if (script.empty()) return salix::datapacket::ResolveStatus::Failed;
        out.addresses = script[std::min(index, script.size() - 1)];
        return salix::datapacket::ResolveStatus::Ok;
    }
};

// Models a transport adapter that resolves each hop, pins, checks freshness and
// peer, then reports hop facts. Variants model faulty or hostile adapters.
struct PinningStream final : salix::datapacket::IConnectionStream {
    ManualClock& clock;
    ScriptedResolver& resolver;
    salix::datapacket::AddressPinner pinner;
    std::vector<std::string> urls;
    std::string peer_override;           // scripted socket peer; empty = the dialed address
    std::uint64_t dial_delay_ms = 0;     // clock advance between pin and dial
    bool naive_reresolve = false;        // resolve again at dial time and trust the new answer
    bool reuse_resolution = false;       // later hops reuse the first hop's resolution time
    std::size_t payload_bytes = 64, served = 0;
    PinningStream(ManualClock& c, ScriptedResolver& r, std::vector<std::string> hop_urls)
        : clock(c), resolver(r), pinner(c, r), urls(std::move(hop_urls)) {}

    // Models an adapter that enforces the driver's default limits (CP8 authority check).
    bool enforced_limits(salix::datapacket::RestrictedFetchLimits& l) const noexcept override {
        l = salix::datapacket::RestrictedFetchLimits{}; return true; }
    bool connect(const salix::datapacket::ManifestItem&,
                 salix::datapacket::StreamConnected& info) override {
        using namespace salix::datapacket;
        std::uint64_t first_resolved = 0;
        for (std::size_t i = 0; i < urls.size(); ++i) {
            AddressPin pin;
            if (pinner.pin(urls[i], pin) != PinVerdict::Pinned) return false;
            if (i == 0) first_resolved = pin.resolved_at_ms();
            clock.now += dial_delay_ms;
            AttestedHop hop;
            hop.url = urls[i];
            hop.tls_chain_validated = hop.tls_hostname_validated = true;
            if (naive_reresolve) {                       // TOCTOU: validated once, dials a fresh answer
                ResolverAnswer again;
                if (resolver.resolve("ignored", again) != ResolveStatus::Ok ||
                    again.addresses.empty()) return false;
                hop.resolved_ips = again.addresses;
                hop.dialed_ip = again.addresses.front();
                hop.connected_ip = peer_override.empty() ? hop.dialed_ip : peer_override;
            } else {
                if (pinner.check_fresh(pin) != PinVerdict::Pinned) return false;
                const std::string peer = peer_override.empty() ? pin.address() : peer_override;
                if (pinner.check_peer(pin, peer) != PinVerdict::Pinned) return false;
                hop.resolved_ips = pin.answers();
                hop.dialed_ip = pin.address();
                hop.connected_ip = peer;
            }
            if (i + 1 < urls.size()) { hop.redirect_status = 302; hop.location = urls[i + 1]; } // CP7 linkage
            hop.resolved_at_ms = (reuse_resolution && i > 0) ? first_resolved : pin.resolved_at_ms();
            hop.dialed_at_ms = clock.now;
            info.hops.push_back(hop);
            clock.now += 1;                              // connect time
        }
        info.http_status = 200;
        info.response_mime = "text/plain";
        return true;
    }
    salix::datapacket::StreamRead read(std::uint8_t* buf, std::size_t capacity) override {
        using namespace salix::datapacket;
        if (served >= payload_bytes) return {StreamState::EndOfStream, 0};
        const std::size_t n = std::min(capacity, payload_bytes - served);
        for (std::size_t i = 0; i < n; ++i) buf[i] = 'x';
        served += n;
        return {StreamState::Data, n};
    }
};
