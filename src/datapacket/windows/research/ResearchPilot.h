#pragma once
// Windows M01 research pilot: explicit proposal, single-use consent, scripted or
// gated search, index selection from the current operation, verified passive
// reading and a bounded citation. Model-free. No live fallback, PDF admission
// or shipping command. Uses IReadingPort and ResearchSession; does not rewrite
// ResearchSession-generated DPM1 identifiers.
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/MonotonicClock.h>
#include <datapacket/ReplayLedger.h>
#include <research/ResearchSession.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace nanshe::win_research {

constexpr std::size_t kMaxProposalBytes = 256;
constexpr std::uint64_t kOperationBudgetMs = 90000;
constexpr std::uint64_t kAggregateByteCap = 3ull * 1024ull * 1024ull;
constexpr std::uint64_t kProviderByteCap = 256ull * 1024ull;

enum class PilotStatus {
    Held = 0,
    Proposed,
    Consented,
    Searched,
    Selected,
    CitationReady,
    Offline,
    Refusal,
    NoSource,
    Cancelled
};

struct OperationScope {
    std::string conversation_id;
    std::string operation_id;
    std::uint64_t epoch = 0;
};

struct ProposalView {
    std::string provider;
    std::string query;
    std::string exposure;
};

struct CitationRecord {
    std::string title;
    std::string url;
    std::string host;
    std::string raw_digest_hex;
    std::string excerpt_digest_hex;
    std::string excerpt;
    std::string citation;
    std::uint32_t raw_bytes = 0;
    bool injection_warning = false;
};

const char* status_name(PilotStatus status) noexcept;

class ResearchPilot {
public:
    ResearchPilot(research::IReadingPort& port,
                  const salix::datapacket::IAttestationVerifier& verifier,
                  salix::datapacket::NonceLedger& ledger,
                  const salix::datapacket::IMonotonicClock& clock);

    void set_provider(std::unique_ptr<research::ISearchProvider> provider);

    PilotStatus bind_scope(const OperationScope& scope);
    PilotStatus propose(const std::string& query_or_note);
    const ProposalView* proposal() const noexcept;
    PilotStatus consent(const OperationScope& scope);
    PilotStatus search(const OperationScope& scope, const std::atomic<bool>& cancelled);
    const std::vector<research::SearchResult>* results() const noexcept;
    PilotStatus select(const OperationScope& scope, std::size_t index);
    PilotStatus read_selected(const OperationScope& scope, const std::atomic<bool>& cancelled);

    PilotStatus status() const noexcept { return status_; }
    const std::string& detail() const noexcept { return detail_; }
    const CitationRecord* citation() const noexcept;
    const std::vector<research::JournalEntry>* journal() const noexcept;
    std::uint64_t bytes_spent() const noexcept { return bytes_spent_; }
    std::uint64_t bytes_remaining() const noexcept;
    const OperationScope& scope() const noexcept { return scope_; }

private:
    bool scope_matches(const OperationScope& scope) const noexcept;
    bool expired() const noexcept;
    bool deadline_passed() const noexcept;
    PilotStatus refuse(PilotStatus status, const std::string& why);
    void clear_outputs();
    bool verify_journal_and_build_citation();

    research::IReadingPort& port_;
    const salix::datapacket::IAttestationVerifier& verifier_;
    salix::datapacket::NonceLedger& ledger_;
    const salix::datapacket::IMonotonicClock& clock_;
    std::unique_ptr<research::ISearchProvider> provider_;
    std::unique_ptr<research::ResearchSession> session_;
    OperationScope scope_;
    bool scope_bound_ = false;
    ProposalView proposal_;
    bool proposal_visible_ = false;
    bool consent_pending_ = false;
    std::size_t selected_index_ = 0;
    bool selected_ = false;
    CitationRecord citation_;
    bool citation_visible_ = false;
    PilotStatus status_ = PilotStatus::Held;
    std::string detail_;
    std::uint64_t started_ms_ = 0;
    std::uint64_t expiry_ms_ = 0;
    std::uint64_t bytes_spent_ = 0;
};

} // namespace nanshe::win_research
