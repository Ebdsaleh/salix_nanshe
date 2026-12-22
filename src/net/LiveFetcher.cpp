#include <net/LiveFetcher.h>
#include <net/SecureRandom.h>
#include <net/SystemResolver.h>
#include <datapacket/NetworkPolicy.h>
#include <datapacket/RedirectingStream.h>
#if !defined(_WIN32)
#include <net/PosixTlsHopTransport.h>
#else
#include <net/WinHttpHopTransport.h>
#endif
#include <algorithm>
#include <utility>
namespace nanshe::net {
using namespace salix::datapacket;

const char* redirect_failure_name(RedirectFailure f) noexcept {
    switch (f) {
    case RedirectFailure::None: return "none"; case RedirectFailure::Cancelled: return "cancelled";
    case RedirectFailure::ClockFault: return "clock-fault"; case RedirectFailure::TimedOut: return "timed-out";
    case RedirectFailure::TooManyHops: return "too-many-redirects"; case RedirectFailure::InvalidRequestUrl: return "invalid-url";
    case RedirectFailure::PinFailed: return "dns-pin-refused"; case RedirectFailure::ConnectFailed: return "connect-failed";
    case RedirectFailure::PeerMismatch: return "peer-mismatch"; case RedirectFailure::TlsUntrusted: return "tls-untrusted";
    case RedirectFailure::CertificateNameMismatch: return "tls-name-mismatch"; case RedirectFailure::BadStatus: return "http-status-refused";
    case RedirectFailure::MissingLocation: return "redirect-missing-location"; case RedirectFailure::AmbiguousLocation: return "redirect-ambiguous-location";
    case RedirectFailure::BadLocation: return "redirect-bad-location"; case RedirectFailure::Downgrade: return "redirect-downgrade";
    case RedirectFailure::Loop: return "redirect-loop"; case RedirectFailure::UnexpectedLocation: return "unexpected-location";
    case RedirectFailure::InvalidLimits: return "invalid-limits"; case RedirectFailure::BadObservation: return "bad-observation";
    }
    return "unknown";
}
const char* pin_verdict_name(PinVerdict v) noexcept {
    switch (v) {
    case PinVerdict::Pinned: return "pinned"; case PinVerdict::InvalidUrl: return "invalid-url";
    case PinVerdict::InvalidPolicy: return "invalid-policy"; case PinVerdict::ResolverFailed: return "dns-failed";
    case PinVerdict::NotFound: return "dns-not-found"; case PinVerdict::NoAnswers: return "dns-no-answers";
    case PinVerdict::TooManyAnswers: return "dns-too-many-answers"; case PinVerdict::DisallowedAddress: return "dns-private-or-special-address";
    case PinVerdict::DuplicateAddress: return "dns-duplicate-address"; case PinVerdict::ClockFault: return "clock-fault";
    case PinVerdict::Stale: return "dns-stale"; case PinVerdict::Changed: return "dns-changed"; case PinVerdict::PeerMismatch: return "peer-mismatch";
    }
    return "unknown";
}
const char* fetch_outcome_name(FetchOutcome o) noexcept {
    switch (o) {
    case FetchOutcome::Ok: return "ok"; case FetchOutcome::Cancelled: return "cancelled"; case FetchOutcome::TimedOut: return "timed-out";
    case FetchOutcome::Oversized: return "oversized"; case FetchOutcome::Incomplete: return "incomplete";
    case FetchOutcome::ConnectFailed: return "connect-failed"; case FetchOutcome::StreamFailed: return "stream-failed";
    case FetchOutcome::ClockFault: return "clock-fault"; case FetchOutcome::SigningFailed: return "signing-failed";
    case FetchOutcome::InvalidArguments: return "invalid-arguments"; case FetchOutcome::LimitsMismatch: return "limits-mismatch";
    }
    return "unknown";
}

bool host_name_permitted(const std::string& host) noexcept {
    if (host.empty() || host.size() > 253) return false;
    std::string h;
    for (const char c : host) h.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
    if (h.back() == '.') return false;
    auto ends = [&](const char* s) {
        const std::string suf(s);
        return h == suf.substr(1) || (h.size() > suf.size() && h.compare(h.size() - suf.size(), suf.size(), suf) == 0);
    };
    if (h.find('.') == std::string::npos) return false;            // single-label names
    for (const char* s : {".localhost", ".local", ".internal", ".lan", ".home.arpa", ".intranet", ".corp",
                          ".localdomain", ".onion", ".invalid", ".test", ".example"})
        if (ends(s)) return false;
    if (h == "metadata.google.internal" || h == "instance-data" || h == "metadata") return false;
    return true;
}

SessionAttestation make_session_attestation(const IMonotonicClock& clock) {
    SessionAttestation s;
    std::vector<std::uint8_t> key;
    if (!secure_random(key, 32)) return s;
    s.signer = std::make_unique<AttestationSigner>(key, clock);
    s.verifier = std::make_unique<HmacAttestationVerifier>(std::move(key));
    return s;
}

std::unique_ptr<INativeHopTransport> make_platform_transport(const IMonotonicClock& clock,
                                                             const std::atomic<bool>& cancelled,
                                                             const TransportSettings& s) {
#if !defined(_WIN32)
    TlsTransportConfig c;
    c.connect_timeout_ms = s.connect_timeout_ms; c.io_timeout_ms = s.io_timeout_ms; c.total_timeout_ms = s.total_timeout_ms;
    c.ca_file = s.ca_file; c.binding = s.binding;
    return std::make_unique<PosixTlsHopTransport>(clock, cancelled, std::move(c));
#else
    WinHttpTransportConfig c;
    c.connect_timeout_ms = s.connect_timeout_ms; c.io_timeout_ms = s.io_timeout_ms; c.total_timeout_ms = s.total_timeout_ms;
    c.binding = s.binding;
    return std::make_unique<WinHttpHopTransport>(clock, cancelled, std::move(c));
#endif
}

LiveReadingFetcher::LiveReadingFetcher(const OnlineGate& gate, AttestationSigner& signer,
                                       const IMonotonicClock& clock, LiveFetchSettings settings)
    : gate_(gate), signer_(signer), clock_(clock), settings_(std::move(settings)) {
    resolver_factory_ = [this](const std::atomic<bool>& c) -> std::unique_ptr<IResolver> {
        return std::make_unique<SystemResolver>(settings_.resolve_timeout_ms, c);
    };
    transport_factory_ = [](const IMonotonicClock& k, const std::atomic<bool>& c, const TransportSettings& t) {
        return make_platform_transport(k, c, t);
    };
}
bool LiveReadingFetcher::bind_headers(HeaderBinding b) {
    if (!header_binding_valid(b)) return false;
    std::lock_guard<std::mutex> g(mutex_);
    binding_ = std::move(b);
    return true;
}
void LiveReadingFetcher::clear_headers() {
    std::lock_guard<std::mutex> g(mutex_);
    for (auto& h : binding_.headers) std::fill(h.second.begin(), h.second.end(), '\0');
    binding_ = HeaderBinding{};
}
void LiveReadingFetcher::set_factories_for_test(ResolverFactory r, TransportFactory t) {
    resolver_factory_ = std::move(r);
    transport_factory_ = std::move(t);
}
FetchDiagnosis LiveReadingFetcher::diagnosis(std::uint64_t id) const {
    std::lock_guard<std::mutex> g(mutex_);
    const auto it = diagnoses_.find(id);
    return it == diagnoses_.end() ? FetchDiagnosis{} : it->second;
}

bool LiveReadingFetcher::acquire(const FetchRequest& request, const std::atomic<bool>& cancelled,
                                 FetchEvidence& result) {
    result = FetchEvidence{};
    FetchDiagnosis d;
    const std::uint64_t start = clock_.now_ms();
    auto record = [&](bool ok) {
        d.ok = ok;
        d.elapsed_ms = clock_.now_ms() - start;
        std::lock_guard<std::mutex> g(mutex_);
        if (diagnoses_.size() >= 256) diagnoses_.erase(diagnoses_.begin());
        diagnoses_[request.item.id] = d;
        return ok;
    };
    if (!gate_.online()) { d.category = "offline"; d.detail = "online mode is disabled; no DNS or network activity"; return record(false); }
    std::string host;
    if (!parse_https_url(request.item.requested_url, host)) { d.category = "url-refused"; d.detail = "not a DataPacket v1 https URL"; return record(false); }
    if (!host_name_permitted(host)) { d.category = "host-refused"; d.detail = "local, internal, reserved or single-label host name"; return record(false); }
    if (!limits_valid(settings_.limits)) { d.category = "invalid-limits"; return record(false); }
    TransportSettings ts;
    ts.connect_timeout_ms = settings_.limits.connect_timeout_ms;
    ts.io_timeout_ms = std::min<std::uint64_t>(settings_.limits.connect_timeout_ms, 10000);
    ts.total_timeout_ms = settings_.limits.total_timeout_ms;
    ts.ca_file = settings_.ca_file;
    { std::lock_guard<std::mutex> g(mutex_); ts.binding = binding_; }
    auto resolver = resolver_factory_(cancelled);
    auto transport = transport_factory_(clock_, cancelled, ts);
    for (auto& h : ts.binding.headers) std::fill(h.second.begin(), h.second.end(), '\0');
    if (!resolver || !transport || !transport->ready()) { d.category = "transport-unavailable"; d.detail = "platform TLS transport could not initialise"; return record(false); }
    RedirectingStream stream(clock_, *resolver, *transport, cancelled, settings_.limits);
    BoundedFetchDriver driver(clock_, signer_, settings_.limits);
    transport->arm();                                     // real socket deadline = driver total
    FetchEvidence ev;
    const FetchOutcome outcome = driver.fetch(request, stream, cancelled, ev);
    d.hops = transport->evidence();
    const RedirectFailure rf = stream.failure();
    const TransportFailure tf = transport->last_failure();
    const PinVerdict pv = stream.pin_verdict();
    auto* sys = dynamic_cast<SystemResolver*>(resolver.get());
    const TransportFailure dns = sys ? sys->last_failure() : TransportFailure::None;
    d.detail = std::string("outcome=") + fetch_outcome_name(outcome) + " redirect=" + redirect_failure_name(rf) +
               " pin=" + pin_verdict_name(pv) + " transport=" + transport_failure_name(tf) +
               " dns=" + transport_failure_name(dns) + " hops_dialed=" + std::to_string(stream.hops_dialed());
    if (outcome == FetchOutcome::Ok) {
        d.category = "ok";
        d.final_url = ev.attestation.observed.hops.empty() ? std::string() : ev.attestation.observed.hops.back().url;
        result = std::move(ev);
        return record(true);
    }
    // Most specific cause first.
    if (outcome == FetchOutcome::Cancelled || rf == RedirectFailure::Cancelled || tf == TransportFailure::Cancelled) d.category = "cancelled";
    else if (tf == TransportFailure::DeadlineExceeded || outcome == FetchOutcome::TimedOut || rf == RedirectFailure::TimedOut) d.category = "timeout";
    else if (rf == RedirectFailure::PinFailed && pv == PinVerdict::DisallowedAddress) d.category = "dns-private-or-special-address";
    else if (rf == RedirectFailure::PinFailed && (dns == TransportFailure::ResolverTimeout)) d.category = "dns-timeout";
    else if (rf == RedirectFailure::PinFailed) d.category = pin_verdict_name(pv);
    else if (rf == RedirectFailure::PeerMismatch) d.category = "peer-mismatch";
    else if (rf == RedirectFailure::TlsUntrusted || tf == TransportFailure::TlsUntrusted) d.category = "tls-untrusted";
    else if (rf == RedirectFailure::CertificateNameMismatch || tf == TransportFailure::TlsNameMismatch) d.category = "tls-name-mismatch";
    else if (tf != TransportFailure::None) d.category = transport_failure_name(tf);
    else if (rf != RedirectFailure::None) d.category = redirect_failure_name(rf);
    else d.category = fetch_outcome_name(outcome);
    return record(false);
}
} // namespace nanshe::net
