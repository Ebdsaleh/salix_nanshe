#pragma once
// "nanshe.research-detail/1": bounded, source-linked retrieval of the evidence behind one
// research call. A research result is kept in memory, addressed by a numeric reference,
// bound to the caller's state directory and optional session, and expires. Retrieval sends
// nothing over the network and runs no model. All record text is untrusted web data.
#include <research/Investigation.h>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace nanshe::online_research_extension {
inline constexpr const char* kDetailContract = "nanshe.research-detail/1";
// max_bytes bounds the whole returned payload.
inline constexpr std::size_t kDetailMinBytes = 1024, kDetailDefaultBytes = 4096, kDetailMaxBytes = 8192;
inline constexpr std::size_t kDetailTextMinBytes = 512, kDetailTextMaxBytes = 768;
inline constexpr std::uint32_t kDefaultEvidenceTtlMs = 600000, kMaxEvidenceTtlMs = 3600000;
inline constexpr std::size_t kEvidenceCapacity = 4;            // results per scope
inline constexpr std::size_t kEvidenceTotal = 16;              // results per process
inline constexpr std::size_t kEvidenceTotalBytes = 1024 * 1024, kEvidenceEntryBytes = 256 * 1024;

struct EvidenceClaim {
    unsigned source = 0;                // citation number [n]
    std::string text;                   // quotation from that source
    std::vector<std::string> needs;     // parts of the question it was matched to
};
struct Evidence {
    std::string state = "no-evidence";  // ok, partial, no-evidence, cancelled, refused-offline, error
    std::string question;
    bool synthetic = false;
    std::vector<std::string> incomplete, queries, unknowns, failures;
    std::vector<research::Citation> sources;
    std::vector<EvidenceClaim> claims;
    std::vector<research::Conflict> conflicts;
    // Served only by view=coverage, so older readers of the default records are unaffected.
    std::vector<std::string> not_checked;           // parts never searched for (subset of unknowns)
    std::vector<research::Coverage> coverage;
    std::vector<research::Selection> selection;
    std::size_t candidates = 0, selection_omitted = 0, evidence_bytes = 0, duplicates = 0;
    std::string follow_up_reason;
    std::string form;                               // phrasing of the comparison
    std::size_t fetched = 0, attempted_failed = 0, not_attempted = 0, claims_omitted = 0;
};

struct DetailQuery {
    std::size_t cursor = 0, offset = 0;  // record index; byte offset into that record's excerpt
    std::string id;                      // one record by evidence id, instead of a cursor
    std::size_t max_bytes = 0;           // 0: the default for the format
    bool text = false;                   // plain text for a 768-byte literal seam
    bool coverage = false;               // view=coverage: coverage and source selection records
    std::string scope;                   // set by the handler; replies then carry `next_page`
};
struct DetailResult {
    bool ok = false;                     // records (or a complete empty set) were returned
    std::string state, payload;
};
// `stop` is polled before each record; once true, no evidence is returned.
DetailResult render_detail(const Evidence& evidence, const std::string& ref, const DetailQuery& query,
                           std::uint64_t expires_in_ms, const std::function<bool()>& stop);
DetailResult detail_refusal(const std::string& state, const std::string& ref, bool text);

struct StoredResult {
    std::shared_ptr<const Evidence> evidence;
    std::string json;                    // the full research JSON (view=full)
    int exit_code = 1;
    std::uint64_t expires_in_ms = 0;
    std::string owner;                   // the host scope that may drop it
};
enum class Lookup { Found, Expired, Unknown };
// Host configuration, never a caller argument.
void set_evidence_ttl_ms(std::uint32_t ttl_ms);
std::string keep_evidence(const std::string& scope, StoredResult result);
std::string unused_ref();                // a number naming nothing (no host scope)
void drop_evidence(const std::string& owner);
std::string page_token(const std::string& scope, const std::string& ref, std::size_t cursor, std::size_t offset);
// False unless the token was made for exactly this scope and reference in this process.
bool open_page_token(const std::string& token, const std::string& scope, const std::string& ref,
                     std::size_t& cursor, std::size_t& offset);
Lookup find_evidence(const std::string& scope, const std::string& ref, StoredResult& out);
} // namespace nanshe::online_research_extension
