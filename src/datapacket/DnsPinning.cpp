#include <datapacket/DnsPinning.h>
#include <datapacket/NetworkPolicy.h>
#include <algorithm>
namespace salix::datapacket {
PinVerdict validate_answers(const std::vector<std::string>& answers) noexcept {
    if (answers.empty()) return PinVerdict::NoAnswers;
    if (answers.size() > MaxPinnedAnswers) return PinVerdict::TooManyAnswers;
    for (const auto& a : answers)
        if (!public_ip(a)) return PinVerdict::DisallowedAddress;
    for (std::size_t i = 0; i < answers.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (answers[i] == answers[j]) return PinVerdict::DuplicateAddress;
    return PinVerdict::Pinned;
}

bool AddressPinner::tick(std::uint64_t& now) {
    now = clock_.now_ms();
    if (seen_ && now < last_ms_) return false;
    last_ms_ = now;
    seen_ = true;
    return true;
}

namespace {
PinVerdict resolve_validated(IResolver& resolver, const std::string& host,
                             std::vector<std::string>& answers) {
    ResolverAnswer r;
    const ResolveStatus s = resolver.resolve(host, r);
    if (s == ResolveStatus::NotFound) return PinVerdict::NotFound;
    if (s != ResolveStatus::Ok) return PinVerdict::ResolverFailed;
    const PinVerdict v = validate_answers(r.addresses);
    if (v == PinVerdict::Pinned) answers = std::move(r.addresses);
    return v;
}
}

PinVerdict AddressPinner::pin(const std::string& url, AddressPin& out) {
    out = AddressPin{};
    if (policy_.max_age_ms == 0 || policy_.max_age_ms > MaxResolutionAgeMs)
        return PinVerdict::InvalidPolicy;
    std::string host;
    if (!parse_https_url(url, host) || host.empty()) return PinVerdict::InvalidUrl;
    std::uint64_t now = 0;
    if (!tick(now)) return PinVerdict::ClockFault;
    std::vector<std::string> answers;
    const PinVerdict v = resolve_validated(resolver_, host, answers);
    if (v != PinVerdict::Pinned) return v;
    AddressPin p;
    p.host_ = std::move(host);
    p.address_ = answers.front();
    p.answers_ = std::move(answers);
    p.resolved_at_ms_ = now;
    out = std::move(p);
    return PinVerdict::Pinned;
}

PinVerdict AddressPinner::revalidate(const AddressPin& pin) {
    if (!pin.valid()) return PinVerdict::NoAnswers;
    std::uint64_t now = 0;
    if (!tick(now)) return PinVerdict::ClockFault;
    std::vector<std::string> fresh;
    const PinVerdict v = resolve_validated(resolver_, pin.host(), fresh);
    if (v != PinVerdict::Pinned) return v;
    return fresh == pin.answers() ? PinVerdict::Pinned : PinVerdict::Changed;
}

PinVerdict AddressPinner::check_fresh(const AddressPin& pin) {
    if (!pin.valid() || policy_.max_age_ms == 0 || policy_.max_age_ms > MaxResolutionAgeMs)
        return PinVerdict::InvalidPolicy;
    std::uint64_t now = 0;
    if (!tick(now)) return PinVerdict::ClockFault;
    return check_fresh_at(pin, now);
}

PinVerdict AddressPinner::check_fresh_at(const AddressPin& pin, std::uint64_t now) const noexcept {
    if (!pin.valid() || policy_.max_age_ms == 0 || policy_.max_age_ms > MaxResolutionAgeMs)
        return PinVerdict::InvalidPolicy;
    if (now < pin.resolved_at_ms()) return PinVerdict::ClockFault;
    return now - pin.resolved_at_ms() > policy_.max_age_ms ? PinVerdict::Stale
                                                            : PinVerdict::Pinned;
}

PinVerdict AddressPinner::check_peer(const AddressPin& pin,
                                     const std::string& connected) const noexcept {
    return pin.accepts_peer(connected) ? PinVerdict::Pinned : PinVerdict::PeerMismatch;
}
} // namespace salix::datapacket
