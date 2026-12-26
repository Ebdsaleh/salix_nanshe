#pragma once
#include <datapacket/DnsPinning.h>
#include <net/NetTypes.h>
#include <atomic>
#include <cstdint>
#include <string>
namespace nanshe::net {
// Real OS resolver (getaddrinfo / GetAddrInfoW), IPv4 answers only (DataPacket v1 policy),
// resolver order preserved, duplicates removed. A blocking OS lookup cannot be pre-empted,
// so it runs on a helper thread and the caller stops waiting at `timeout_ms` (the thread is
// detached and finishes in the background; its result is then discarded). Validation of the
// answers (public only, <= 8, ...) stays with DataPacket's AddressPinner.
class SystemResolver final : public salix::datapacket::IResolver {
public:
    SystemResolver(std::uint64_t timeout_ms, const std::atomic<bool>& cancelled)
        : timeout_ms_(timeout_ms), cancelled_(cancelled) {}
    salix::datapacket::ResolveStatus resolve(const std::string& host,
                                             salix::datapacket::ResolverAnswer& out) override;
    TransportFailure last_failure() const noexcept { return failure_; }
private:
    std::uint64_t timeout_ms_;
    const std::atomic<bool>& cancelled_;
    TransportFailure failure_ = TransportFailure::None;
};
} // namespace nanshe::net
