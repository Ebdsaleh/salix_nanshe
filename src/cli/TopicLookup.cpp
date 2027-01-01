#include <cli/TopicLookup.h>
#include <cli/LiveReadingPort.h>
#include <datapacket/MonotonicClock.h>
#include <datapacket/ReplayLedger.h>
#include <research/GroundedPrompt.h>
#include <research/HtmlText.h>
#include <research/ResearchSession.h>
#include <research/SearchProvider.h>
namespace nanshe::cli {
struct TopicLookup::State {
    salix::datapacket::SteadyClock clock;
    nanshe::net::SessionAttestation keys = nanshe::net::make_session_attestation(clock);
    salix::datapacket::NonceLedger ledger{clock, salix::datapacket::ReplayPolicy{}};
    nanshe::net::OnlineGate gate;
    std::unique_ptr<nanshe::net::LiveReadingFetcher> fetcher;
    std::unique_ptr<LiveReadingPort> port;
    std::unique_ptr<nanshe::research::ResearchSession> session;
};
namespace {
struct GateScope {                       // online only while this explicit command runs
    nanshe::net::OnlineGate& gate;
    explicit GateScope(nanshe::net::OnlineGate& g) : gate(g) { gate.enable(); }
    ~GateScope() { gate.disable(); }
};
std::string one_line(const std::string& s) {
    std::string o;
    for (const char c : s) o.push_back(c == '\n' || c == '\r' || c == '\t' ? ' ' : c);
    std::string collapsed;
    for (const char c : o) if (!(c == ' ' && !collapsed.empty() && collapsed.back() == ' ')) collapsed.push_back(c);
    return collapsed;
}
} // namespace
TopicLookup::TopicLookup() : state_(std::make_unique<State>()) {
    if (!state_->keys.valid()) return;
    state_->fetcher = std::make_unique<nanshe::net::LiveReadingFetcher>(state_->gate, *state_->keys.signer, state_->clock);
    state_->port = std::make_unique<LiveReadingPort>(state_->gate, *state_->fetcher);
    state_->session = std::make_unique<nanshe::research::ResearchSession>(*state_->port, *state_->keys.verifier, state_->ledger);
    state_->session->set_provider(nanshe::research::make_wikipedia_provider("en"));
}
TopicLookup::~TopicLookup() = default;
void TopicLookup::set_factories_for_test(nanshe::net::LiveReadingFetcher::ResolverFactory r,
                                         nanshe::net::LiveReadingFetcher::TransportFactory t) {
    if (state_->fetcher) state_->fetcher->set_factories_for_test(std::move(r), std::move(t));
}
TopicEvidence TopicLookup::lookup(const std::string& topic, const std::atomic<bool>& cancelled) {
    TopicEvidence out;
    if (!state_->session) { out.status = 6; out.failure = "OS random source unavailable"; return out; }
    if (!nanshe::research::query_acceptable(topic)) { out.status = 1; out.failure = "query-refused"; return out; }
    GateScope online(state_->gate);
    state_->session->clear_sources();
    const auto s = state_->session->search(topic, 3, cancelled);
    if (!s.ok || s.results.empty()) { out.status = 3; out.failure = s.category + (s.detail.empty() ? "" : " " + s.detail); return out; }
    const auto& top = s.results.front();
    if (!top.fetchable) { out.status = 3; out.failure = "top result is not a DataPacket v1 https URL"; return out; }
    const auto r = state_->session->read({top.url}, {top.title}, cancelled);
    if (r.added.empty() || state_->session->sources().empty()) { out.status = 4; out.failure = r.failures.empty() ? "read failed" : r.failures.front(); return out; }
    const auto& src = state_->session->sources().back();
    std::string head = "LIVE WEB SOURCE: " + src.final_url + "\n";
    head += "TITLE: " + nanshe::research::sanitize_for_model(nanshe::research::utf8_prefix(one_line(top.title), 120)) + "\n";
    head += "DATAPACKET: SDP1 PassiveText sha256=" + src.digest_hex.substr(0, 16) + " bytes=" + std::to_string(src.bytes) + " (DPR1 reading lane)\n";
    const std::string prefix = "EXTRACT (untrusted; text only): ";
    if (head.size() + prefix.size() + 40 > 700) { out.status = 5; out.failure = "source header exceeds evidence budget"; return out; }
    const std::size_t room = 700 - head.size() - prefix.size() - 1 - 22;   // newline + truncation marker
    const std::string text = nanshe::research::sanitize_for_model(one_line(src.text));
    std::string ex = nanshe::research::sanitize_for_model(one_line(nanshe::research::relevant_excerpt(src.text, topic, room)));
    ex = nanshe::research::utf8_prefix(ex, room);
    if (ex.empty()) { out.status = 4; out.failure = "no-readable-text"; return out; }
    out.source_text = head + prefix + ex + "\n";
    if (ex.size() < text.size()) out.source_text += "[EXTRACT TRUNCATED]\n";
    if (out.source_text.size() > 700) { out.status = 5; out.source_text.clear(); out.failure = "evidence over budget"; return out; }
    out.status = 0;
    return out;
}
} // namespace nanshe::cli
