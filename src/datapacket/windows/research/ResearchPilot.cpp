#include "ResearchPilot.h"
#include <datapacket/DataPacket.h>
#include <datapacket/Manifest.h>
#include <datapacket/Sha256.h>
#include <research/GroundedPrompt.h>

namespace nanshe::win_research {
namespace {

std::string trim_copy(const std::string& in) {
    std::size_t b = 0;
    while (b < in.size() && (in[b] == ' ' || in[b] == '\t')) ++b;
    std::size_t e = in.size();
    while (e > b && (in[e - 1] == ' ' || in[e - 1] == '\t')) --e;
    return in.substr(b, e - b);
}

bool has_control(const std::string& s) noexcept {
    for (const unsigned char c : s) {
        if (c < 0x20 || c == 0x7f) return true;
    }
    return false;
}

bool looks_ambiguous(const std::string& q) noexcept {
    if (q.empty()) return true;
    if (q.front() == '/') return true;
    if (q.find("://") != std::string::npos) return true;
    return false;
}

std::string hex_of(const salix::datapacket::Digest& d) {
    return research::hex_digest(d);
}

} // namespace

const char* status_name(PilotStatus status) noexcept {
    switch (status) {
    case PilotStatus::Held: return "held";
    case PilotStatus::Proposed: return "proposed";
    case PilotStatus::Consented: return "consented";
    case PilotStatus::Searched: return "searched";
    case PilotStatus::Selected: return "selected";
    case PilotStatus::CitationReady: return "citation-ready";
    case PilotStatus::Offline: return "offline";
    case PilotStatus::Refusal: return "refusal";
    case PilotStatus::NoSource: return "no-source";
    case PilotStatus::Cancelled: return "cancelled";
    }
    return "unknown";
}

ResearchPilot::ResearchPilot(research::IReadingPort& port,
                             const salix::datapacket::IAttestationVerifier& verifier,
                             salix::datapacket::NonceLedger& ledger,
                             const salix::datapacket::IMonotonicClock& clock)
    : port_(port), verifier_(verifier), ledger_(ledger), clock_(clock) {
    provider_ = research::make_wikipedia_provider("en");
}

void ResearchPilot::set_provider(std::unique_ptr<research::ISearchProvider> provider) {
    provider_ = std::move(provider);
}

bool ResearchPilot::scope_matches(const OperationScope& scope) const noexcept {
    return scope_bound_ && scope.conversation_id == scope_.conversation_id &&
           scope.operation_id == scope_.operation_id && scope.epoch == scope_.epoch;
}

bool ResearchPilot::expired() const noexcept {
    return scope_bound_ && clock_.now_ms() > expiry_ms_;
}

bool ResearchPilot::deadline_passed() const noexcept {
    return scope_bound_ && clock_.now_ms() > started_ms_ + kOperationBudgetMs;
}

std::uint64_t ResearchPilot::bytes_remaining() const noexcept {
    return bytes_spent_ >= kAggregateByteCap ? 0 : (kAggregateByteCap - bytes_spent_);
}

void ResearchPilot::clear_outputs() {
    proposal_visible_ = false;
    consent_pending_ = false;
    selected_ = false;
    citation_visible_ = false;
    citation_ = CitationRecord{};
    proposal_ = ProposalView{};
}

PilotStatus ResearchPilot::refuse(PilotStatus status, const std::string& why) {
    clear_outputs();
    status_ = status;
    detail_ = why;
    return status_;
}

const ProposalView* ResearchPilot::proposal() const noexcept {
    return proposal_visible_ ? &proposal_ : nullptr;
}

const CitationRecord* ResearchPilot::citation() const noexcept {
    return citation_visible_ && status_ == PilotStatus::CitationReady ? &citation_ : nullptr;
}

const std::vector<research::JournalEntry>* ResearchPilot::journal() const noexcept {
    if (!session_ || status_ == PilotStatus::Held || status_ == PilotStatus::Refusal ||
        status_ == PilotStatus::Offline || status_ == PilotStatus::Cancelled) {
        return nullptr;
    }
    return &session_->journal();
}

PilotStatus ResearchPilot::bind_scope(const OperationScope& scope) {
    if (scope.conversation_id.empty() || scope.operation_id.empty() || scope.epoch == 0) {
        return refuse(PilotStatus::Refusal, "scope requires conversation, operation and epoch");
    }
    scope_ = scope;
    scope_bound_ = true;
    started_ms_ = clock_.now_ms();
    expiry_ms_ = started_ms_ + kOperationBudgetMs;
    bytes_spent_ = 0;
    session_.reset();
    clear_outputs();
    status_ = PilotStatus::Held;
    detail_.clear();
    return status_;
}

PilotStatus ResearchPilot::propose(const std::string& query_or_note) {
    if (!scope_bound_) return refuse(PilotStatus::Refusal, "no operation scope");
    if (expired() || deadline_passed()) return refuse(PilotStatus::Refusal, "operation expired");
    if (status_ == PilotStatus::Consented || status_ == PilotStatus::Searched ||
        status_ == PilotStatus::Selected) {
        return refuse(PilotStatus::Refusal, "one in-flight operation");
    }
    const std::string query = trim_copy(query_or_note);
    if (query.empty() || query.size() > kMaxProposalBytes) {
        return refuse(PilotStatus::Refusal, "proposal must be 1-256 UTF-8 bytes after trim");
    }
    if (has_control(query) || looks_ambiguous(query)) {
        return refuse(PilotStatus::Refusal, "proposal rejected: controls or ambiguous intent");
    }
    if (!provider_) return refuse(PilotStatus::Refusal, "no provider");
    std::string why;
    if (!provider_->configured(why)) return refuse(PilotStatus::Refusal, why);
    clear_outputs();
    proposal_.provider = provider_->id();
    proposal_.query = query;
    proposal_.exposure = "search query to " + provider_->display_name() +
                         "; selected page fetch only after operator index choice";
    proposal_visible_ = true;
    consent_pending_ = false;
    status_ = PilotStatus::Proposed;
    detail_.clear();
    return status_;
}

PilotStatus ResearchPilot::consent(const OperationScope& scope) {
    if (!scope_matches(scope)) return refuse(PilotStatus::Refusal, "consent scope mismatch");
    if (expired() || deadline_passed()) return refuse(PilotStatus::Refusal, "operation expired");
    if (status_ != PilotStatus::Proposed || !proposal_visible_) {
        return refuse(PilotStatus::Refusal, "no pending proposal");
    }
    consent_pending_ = true;
    status_ = PilotStatus::Consented;
    detail_.clear();
    return status_;
}

PilotStatus ResearchPilot::search(const OperationScope& scope, const std::atomic<bool>& cancelled) {
    if (!scope_matches(scope)) return refuse(PilotStatus::Refusal, "search scope mismatch");
    if (cancelled.load()) return refuse(PilotStatus::Cancelled, "cancelled before search");
    if (expired() || deadline_passed()) return refuse(PilotStatus::Refusal, "operation expired");
    if (!consent_pending_ || status_ != PilotStatus::Consented) {
        return refuse(PilotStatus::Refusal, "search requires unused consent");
    }
    consent_pending_ = false; // consume on starting
    if (!port_.online()) return refuse(PilotStatus::Offline, "online mode is OFF");
    if (bytes_remaining() < kProviderByteCap && bytes_remaining() == 0) {
        return refuse(PilotStatus::Refusal, "aggregate quota exhausted");
    }
    session_ = std::make_unique<research::ResearchSession>(port_, verifier_, ledger_);
    if (provider_ && provider_->id() == "wikipedia") {
        session_->set_provider(research::make_wikipedia_provider("en"));
    } else {
        session_->set_provider(research::make_wikipedia_provider("en"));
    }
    const auto out = session_->search(proposal_.query, 5, cancelled);
    if (cancelled.load()) return refuse(PilotStatus::Cancelled, "cancelled during search");
    if (!out.ok) {
        if (out.category == "offline") return refuse(PilotStatus::Offline, out.detail);
        if (out.category == "no-results") {
            status_ = PilotStatus::NoSource;
            detail_ = out.detail.empty() ? "no results" : out.detail;
            citation_visible_ = false;
            return status_;
        }
        return refuse(PilotStatus::Refusal, out.category + (out.detail.empty() ? "" : (": " + out.detail)));
    }
    if (out.results.empty()) {
        status_ = PilotStatus::NoSource;
        detail_ = "no results";
        citation_visible_ = false;
        return status_;
    }
    status_ = PilotStatus::Searched;
    detail_.clear();
    citation_visible_ = false;
    return status_;
}

const std::vector<research::SearchResult>* ResearchPilot::results() const noexcept {
    if (!session_ || (status_ != PilotStatus::Searched && status_ != PilotStatus::Selected &&
                      status_ != PilotStatus::CitationReady && status_ != PilotStatus::NoSource)) {
        return nullptr;
    }
    return &session_->last_results();
}

PilotStatus ResearchPilot::select(const OperationScope& scope, std::size_t index) {
    if (!scope_matches(scope)) return refuse(PilotStatus::Refusal, "select scope mismatch");
    if (expired() || deadline_passed()) return refuse(PilotStatus::Refusal, "operation expired");
    if (status_ != PilotStatus::Searched || !session_) {
        return refuse(PilotStatus::Refusal, "select requires current search results");
    }
    const auto& results = session_->last_results();
    if (index >= results.size()) return refuse(PilotStatus::Refusal, "selection index out of range");
    if (!results[index].fetchable) return refuse(PilotStatus::Refusal, "selected result is not fetchable");
    selected_index_ = index;
    selected_ = true;
    status_ = PilotStatus::Selected;
    detail_.clear();
    citation_visible_ = false;
    return status_;
}

bool ResearchPilot::verify_journal_and_build_citation() {
    if (!session_ || session_->sources().empty() || session_->journal().size() < 2) return false;
    const auto& journal = session_->journal();
    const auto& search_j = journal[journal.size() - 2];
    const auto& read_j = journal.back();
    salix::datapacket::DataPacketManifest search_m, read_m;
    if (!salix::datapacket::decode_manifest(search_j.dpm1, search_m)) return false;
    if (!salix::datapacket::decode_manifest(read_j.dpm1, read_m)) return false;
    if (search_j.dpr1.empty() || read_j.dpr1.empty()) return false;
    if (read_j.packet_sha256.size() != 1) return false;
    const auto& src = session_->sources().back();
    if (src.digest_hex != read_j.packet_sha256.front()) return false;
    const std::string excerpt = research::relevant_excerpt(src.text, proposal_.query, 400);
    if (excerpt.empty()) return false;
    const auto excerpt_digest = salix::datapacket::sha256(
        reinterpret_cast<const std::uint8_t*>(excerpt.data()), excerpt.size());
    citation_.title = src.title;
    citation_.url = src.final_url;
    citation_.host = src.host;
    citation_.raw_digest_hex = src.digest_hex;
    citation_.excerpt_digest_hex = hex_of(excerpt_digest);
    citation_.excerpt = excerpt;
    citation_.raw_bytes = src.bytes;
    citation_.injection_warning = src.injection_warning;
    citation_.citation =
        "SOURCE [1]\nTITLE: " + src.title + "\nURL: " + src.final_url +
        "\nRAW-SHA256: " + citation_.raw_digest_hex +
        "\nEXCERPT-SHA256: " + citation_.excerpt_digest_hex +
        "\nQUOTE:\n" + excerpt + "\n";
    if (citation_.raw_digest_hex == citation_.excerpt_digest_hex) return false;
    return true;
}

PilotStatus ResearchPilot::read_selected(const OperationScope& scope, const std::atomic<bool>& cancelled) {
    if (!scope_matches(scope)) return refuse(PilotStatus::Refusal, "read scope mismatch");
    if (cancelled.load()) return refuse(PilotStatus::Cancelled, "cancelled before read");
    if (expired() || deadline_passed()) return refuse(PilotStatus::Refusal, "operation expired");
    if (status_ != PilotStatus::Selected || !selected_ || !session_) {
        return refuse(PilotStatus::Refusal, "read requires a current index selection");
    }
    if (!port_.online()) return refuse(PilotStatus::Offline, "online mode is OFF");
    const auto& results = session_->last_results();
    if (selected_index_ >= results.size()) return refuse(PilotStatus::Refusal, "selection stale");
    const auto& chosen = results[selected_index_];
    const auto out = session_->read({chosen.url}, {chosen.title}, cancelled);
    if (cancelled.load()) return refuse(PilotStatus::Cancelled, "cancelled during read");
    if (out.added.empty()) {
        const std::string why = out.failures.empty() ? "no source" : out.failures.front();
        if (why.find("online mode is OFF") != std::string::npos) return refuse(PilotStatus::Offline, why);
        if (why.find("cancelled") != std::string::npos) return refuse(PilotStatus::Cancelled, why);
        return refuse(PilotStatus::NoSource, why);
    }
    const auto& src = session_->sources().back();
    if (src.bytes > bytes_remaining()) return refuse(PilotStatus::Refusal, "aggregate quota exceeded");
    bytes_spent_ += src.bytes;
    if (!verify_journal_and_build_citation()) {
        return refuse(PilotStatus::Refusal, "journal or packet verification failed");
    }
    citation_visible_ = true;
    status_ = PilotStatus::CitationReady;
    detail_.clear();
    return status_;
}

} // namespace nanshe::win_research
