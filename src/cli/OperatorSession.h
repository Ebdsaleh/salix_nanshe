#ifndef SALIX_NANSHE_OPERATOR_SESSION_H
#define SALIX_NANSHE_OPERATOR_SESSION_H
// Operator commands shared by every Nanshe console front end (nanshe-research on POSIX and
// Windows, Windows chat-tools): staged multi-source reading (BICP), offline VCCC research
// requests, and consignment import/status. One implementation, one set of authority rules:
//   - files and delivery folders only as the operator names them, inside one source root
//     (nanshe_operator_sources); read-only;
//   - model calls only through the caller's existing InferenceWorker (stage + record seams),
//     one at a time, within BICP's ledger; NSH1 and ordinary turns are untouched;
//   - no network, no execution; consigned and fetched text is passive data.
// Persistence: with `ledger_dir` set, the request ledger is the N1 option-B file
// (developer-implemented; explicit owner option selection not established). Its cross-session
// replay detection holds only while the local ledger and its folder stay intact and
// trustworthy: deleting the ledger is indistinguishable from first use. Empty = RAM only.
#include <bicp/Bicp.h>
#include <cli/OperatorSources.h>
#include <consignment/Consignment.h>
#include <core/GenerationTurn.h>
#include <core/InferenceWorker.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::operator_session {

struct OperatorConfig {
    std::string source_root;                 // "" = current directory
    std::string ledger_dir;                  // N1-B persistent ledger + issued manifests; "" = RAM only
    std::string manifest_dir;                // without a ledger: where /request issue writes the manifest; "" = print only
    std::uint32_t staged_max_calls = 6;
    std::uint64_t staged_deadline_ms = 180000;
    std::uint64_t max_answer_bytes = 65536;
    bool show_plan = false;
    std::string model_label;                 // part of the BICP artifact epoch
    std::string no_model_message = "[Nanshe] no local model loaded (start with --model MODEL.gguf)";
    std::string nothing_to_read = "[Nanshe] nothing to read: /add a local file, /open a search result or /consignment import first";
};

// A fetched page already admitted by the DataPacket reading lane, in its model-safe derived form.
struct ResearchSnapshot {
    int number = 0;
    std::string title, host, final_url, fetched_utc, digest_hex, text;
};

struct OperatorHooks {
    std::function<void(const std::string& kind, const std::string& json_fields)> journal;
    bool journal_answers = false;
    std::function<std::vector<ResearchSnapshot>()> research_sources;
    std::function<bool()> pressure;          // true = do not start another stage
    // Called after a finished staged exchange was recorded in the engine's history, so a
    // front end that mirrors history (chat-tools checkpoints) can append the same exchange.
    std::function<void(const std::string& user, const std::string& answer, bool partial)> recorded;
};

class OperatorSession {
public:
    OperatorSession(OperatorConfig config, OperatorHooks hooks, core::InferenceWorker* worker,
                    std::ostream& out, std::atomic<bool>& cancel);
    // Loads the persistent ledger when configured. False (with a message) = refuse to start.
    bool start(std::string& error);
    // Handles /add /files /forget /show /request ... /consignment ... /consignments /staged
    // /bicp. Returns false when `line` is not one of these commands.
    bool handle(const std::string& line);
    bool add_local(const std::string& arg);
    bool issue_manifest_file(const std::string& arg);
    bool import_consignment(const std::string& folder_arg);
    // Reads one VCCC acknowledgement (VCCC-RCA 1) as status only: it admits nothing and
    // changes no ledger state. True when it is bound to a request this session knows.
    bool check_acknowledgement(const std::string& file_arg);
    // 0 completed, 1 partial, 3 cancelled/failed/refused.
    int run_staged(const std::string& question);
    static const char* help_text();
    std::size_t local_count() const noexcept { return local_sources.size(); }
    std::size_t consigned_count() const noexcept { return consigned.size(); }
    const consignment::RequestLedger& ledger() const noexcept { return ledger_; }

private:
    void journal(const std::string& kind, const std::string& fields);
    std::uint64_t now() const { return clock_.now_ms(); }

    OperatorConfig cfg_;
    OperatorHooks hooks_;
    core::InferenceWorker* worker_;
    std::ostream& out_;
    std::atomic<bool>& cancel_;
    core::SteadyMonoClock clock_;
    bool ledger_persistent_ = false;
    std::map<consignment::Digest, consignment::Digest> imported_reports_;   // manifest -> report.sdp1 digest

    std::vector<operator_sources::LocalSource> local_sources;
    std::unique_ptr<bicp::SourceSet> last_staged_set;
    std::string last_staged_answer;
    consignment::RequestLedger ledger_;
    std::optional<consignment::ResearchRequest> draft;
    std::vector<consignment::Proposal> proposals;
    std::vector<consignment::IntakeResult> consigned;
    std::uint64_t request_seq_ = 0;
};

std::string json_escape(const std::string& s);

// A citation reference as typed after /show: "S<n> L<a>" or "S<n> L<a>-L<b>", optionally
// inside one pair of brackets. Upper-case S and L, decimal digits only (at most 9 each, so
// no overflow), every value at least 1, last >= first, one or more spaces or tabs between the
// S and L parts and nothing else: no signs, no spaces inside "L<a>-L<b>", no trailing text.
// Replaces sscanf (MSVC C4996), which also accepted negatives, overflow and trailing junk.
struct LineRef {
    unsigned source = 0, first = 0, last = 0;
};
bool parse_line_ref(std::string_view text, LineRef& out) noexcept;

} // namespace nanshe::operator_session
#endif
