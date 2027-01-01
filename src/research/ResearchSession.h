#pragma once
// User-initiated research session (M01). Every byte retrieved from the network - provider
// search responses AND selected pages - crosses the Salix DataPacket reading lane:
//   DPM1 manifest (the operator-approved request) -> injected IRestrictedFetcher ->
//   signed observation re-verified by ReadingConsignment -> DPR1 event journal ->
//   SDP1 PassiveText packet -> decoded here (hash re-checked) -> bounded text.
// The session itself has no network, provider-credential storage, model, or tool authority.
#include <datapacket/ConnectionAttestation.h>
#include <datapacket/ReadingConsignment.h>
#include <datapacket/ReplayLedger.h>
#include <research/SearchProvider.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>
namespace nanshe::research {
// What the session needs from the transport side (implemented by the CLI over
// nanshe::net::LiveReadingFetcher, and by scripted fetchers in offline tests).
class IReadingPort {
public:
    virtual ~IReadingPort() = default;
    virtual bool online() const = 0;
    virtual salix::datapacket::IRestrictedFetcher& fetcher() = 0;
    virtual bool bind_headers(const std::string& host, const std::vector<std::pair<std::string, std::string>>& headers) = 0;
    virtual void clear_headers() = 0;
    // Typed failure category + bounded detail for one manifest item (no secrets).
    virtual std::string failure(std::uint64_t item_id, std::string& detail) = 0;
    // Human-readable OS/TLS observations for the hops of one item.
    virtual std::vector<std::string> hop_lines(std::uint64_t item_id) = 0;
};
struct Source {
    unsigned number = 0;
    std::string title, requested_url, final_url, host, mime, digest_hex, fetched_utc, provider_query;
    std::uint32_t bytes = 0;
    std::vector<std::string> redirect_chain, connected_ips, tls_lines;
    std::string text;            // extracted, bounded, UNTRUSTED
    bool truncated = false, injection_warning = false;
};
struct SearchOutcome {
    bool ok = false;
    std::string category, detail, provider;
    std::vector<SearchResult> results;
    std::vector<std::string> tls_lines;
};
struct ReadOutcome {
    std::vector<unsigned> added;
    std::vector<std::string> failures;   // "url: category (detail)"
};
struct JournalEntry {
    std::string kind;                    // "search" or "read"
    std::uint64_t manifest_id = 0;
    std::vector<std::uint8_t> dpm1, dpr1;
    std::vector<std::string> packet_sha256;
};
class ResearchSession {
public:
    ResearchSession(IReadingPort& port, const salix::datapacket::IAttestationVerifier& verifier,
                    salix::datapacket::NonceLedger& ledger);
    void set_provider(std::unique_ptr<ISearchProvider> provider) { provider_ = std::move(provider); }
    const ISearchProvider* provider() const noexcept { return provider_.get(); }
    SearchOutcome search(const std::string& query, unsigned count, const std::atomic<bool>& cancelled);
    // Reads up to 3 operator-approved https URLs. `titles` (optional, same length) labels them.
    ReadOutcome read(const std::vector<std::string>& urls, const std::vector<std::string>& titles,
                     const std::atomic<bool>& cancelled);
    const std::vector<SearchResult>& last_results() const noexcept { return results_; }
    const std::vector<Source>& sources() const noexcept { return sources_; }
    void clear_sources() { sources_.clear(); }
    const std::vector<JournalEntry>& journal() const noexcept { return journal_; }
private:
    std::uint64_t next_id();
    IReadingPort& port_;
    const salix::datapacket::IAttestationVerifier& verifier_;
    salix::datapacket::NonceLedger& ledger_;
    std::unique_ptr<ISearchProvider> provider_;
    std::vector<SearchResult> results_;
    std::vector<Source> sources_;
    std::vector<JournalEntry> journal_;
    std::mt19937_64 ids_;
    unsigned next_number_ = 1;
    std::string last_query_;
};
std::string hex_digest(const salix::datapacket::Digest& d);
std::string utc_iso8601(std::uint64_t epoch_ms);
} // namespace nanshe::research
