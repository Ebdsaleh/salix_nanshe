#include <datapacket/RedirectingStream.h>
#include <datapacket/NetworkPolicy.h>
#include <algorithm>
namespace salix::datapacket {
bool RedirectingStream::connect(const ManifestItem& item, StreamConnected& info) {
    failure_ = RedirectFailure::None;
    pin_verdict_ = PinVerdict::Pinned;
    location_verdict_ = LocationVerdict::Ok;
    dialed_ = 0;
    info = StreamConnected{};
    if (open_) { transport_.close(); open_ = false; }
    const bool ok = run(item, info);
    if (!ok) { info = StreamConnected{}; close(); }
    return ok;
}

void RedirectingStream::close() {
    if (open_) { transport_.close(); open_ = false; }
}

StreamRead RedirectingStream::read(std::uint8_t* buffer, std::size_t capacity) {
    if (!open_ || failure_ != RedirectFailure::None) return StreamRead{};
    return transport_.read(buffer, capacity);
}

bool RedirectingStream::run(const ManifestItem& item, StreamConnected& info) {
    std::uint64_t now = clock_.now_ms();
    const std::uint64_t start = now;
    std::uint64_t last = now;
    auto tick = [&]() {
        now = clock_.now_ms();
        if (now < last) return false;
        last = now;
        return true;
    };
    std::string url = item.requested_url;        // hop 0 is the manifest URL, unchanged
    std::vector<std::string> visited;
    for (;;) {
        if (cancelled_.load()) return fail(RedirectFailure::Cancelled);
        if (!tick()) return fail(RedirectFailure::ClockFault);
        if (now - start > limits_.total_timeout_ms) return fail(RedirectFailure::TimedOut);
        const std::size_t index = info.hops.size();
        if (index > limits_.max_redirects || index >= MaxAttestedHops)
            return fail(RedirectFailure::TooManyHops);
        std::string canonical;
        if (!canonicalise_https_url(url, canonical)) return fail(RedirectFailure::InvalidRequestUrl);
        if (std::find(visited.begin(), visited.end(), canonical) != visited.end())
            return fail(RedirectFailure::Loop);
        visited.push_back(canonical);
        std::string host;
        if (!parse_https_url(url, host)) return fail(RedirectFailure::InvalidRequestUrl);

        const std::uint64_t hop_start = now;
        AddressPin pin;
        pin_verdict_ = pinner_.pin(url, pin);          // fresh resolution for EVERY hop
        if (pin_verdict_ != PinVerdict::Pinned) return fail(RedirectFailure::PinFailed);
        if (cancelled_.load()) return fail(RedirectFailure::Cancelled);
        pin_verdict_ = pinner_.check_fresh(pin);
        if (pin_verdict_ != PinVerdict::Pinned) return fail(RedirectFailure::PinFailed);
        if (!tick()) return fail(RedirectFailure::ClockFault);
        // The deadline and the hop window include resolution time; nothing is dialed once either has passed.
        if (now - start > limits_.total_timeout_ms ||
            now - hop_start > limits_.connect_timeout_ms) return fail(RedirectFailure::TimedOut);
        const std::uint64_t dialed_at = now;

        HopResponse r;
        open_ = true;                                   // close() is owed after every attempt
        ++dialed_;
        if (!transport_.open(HopDial{url, host, pin.address()}, r))
            return fail(RedirectFailure::ConnectFailed);
        if (!tick()) return fail(RedirectFailure::ClockFault);
        if (now - start > limits_.total_timeout_ms ||
            now - hop_start > limits_.connect_timeout_ms) return fail(RedirectFailure::TimedOut);
        if (cancelled_.load()) return fail(RedirectFailure::Cancelled);

        pin_verdict_ = pinner_.check_peer(pin, r.peer_ip);
        if (pin_verdict_ != PinVerdict::Pinned || !approved_endpoint(pin.answers(), r.peer_ip))
            return fail(RedirectFailure::PeerMismatch);
        if (!r.tls_chain_validated) return fail(RedirectFailure::TlsUntrusted);
        if (!r.tls_hostname_validated || r.tls_server_name != host)
            return fail(RedirectFailure::CertificateNameMismatch);

        AttestedHop hop;
        hop.url = url;
        hop.resolved_ips = pin.answers();
        hop.dialed_ip = pin.address();
        hop.connected_ip = r.peer_ip;
        hop.tls_chain_validated = r.tls_chain_validated;
        hop.tls_hostname_validated = r.tls_hostname_validated;
        hop.resolved_at_ms = pin.resolved_at_ms();
        hop.dialed_at_ms = dialed_at;

        if (r.status == 200) {
            if (!r.locations.empty()) return fail(RedirectFailure::UnexpectedLocation);
            info.hops.push_back(std::move(hop));
            info.http_status = 200;
            info.response_mime = r.mime;
            info.has_declared_length = r.has_declared_length;
            info.declared_length = r.declared_length;
            return true;                                // transport stays open for read()
        }
        if (!is_redirect_status(r.status)) return fail(RedirectFailure::BadStatus);
        if (r.locations.empty()) return fail(RedirectFailure::MissingLocation);
        if (r.locations.size() != 1) return fail(RedirectFailure::AmbiguousLocation);
        std::string next;
        location_verdict_ = resolve_redirect_target(canonical, r.locations.front(), next);
        if (location_verdict_ != LocationVerdict::Ok)
            return fail(location_verdict_ == LocationVerdict::Downgrade
                            ? RedirectFailure::Downgrade : RedirectFailure::BadLocation);
        if (std::find(visited.begin(), visited.end(), next) != visited.end())
            return fail(RedirectFailure::Loop);         // refused BEFORE the next resolution
        hop.redirect_status = r.status;
        hop.location = r.locations.front();
        info.hops.push_back(std::move(hop));
        transport_.close();                              // hop closed before the next is authorised
        open_ = false;
        url = std::move(next);
    }
}
} // namespace salix::datapacket
