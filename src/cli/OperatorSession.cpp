// Operator commands shared by Nanshe console front ends: see OperatorSession.h.
#include <cli/OperatorSession.h>
#include <core/Utf8Path.h>
#include <bicp/WorkerStageRunner.h>
#include <datapacket/Sha256.h>
#include <algorithm>
#include <chrono>
#include <cstdio>  // std::snprintf (not deprecated by MSVC)
#include <filesystem>
#include <fstream>
#include <sstream>

namespace nanshe::operator_session {

namespace rc = nanshe::consignment;
using namespace nanshe::operator_sources;

std::string json_escape(const std::string& s) {
    std::string o;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break; case '\r': o += "\\r"; break; case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o.push_back(static_cast<char>(c));
        }
    }
    return o;
}

bool parse_line_ref(std::string_view t, LineRef& out) noexcept {
    out = LineRef{};
    if (t.size() >= 2 && t.front() == '[' && t.back() == ']') t = t.substr(1, t.size() - 2);
    std::size_t i = 0;
    auto number = [&](unsigned& v) noexcept {
        const std::size_t start = i;
        unsigned long long acc = 0;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') {
            if (i - start == 9) return false;  // at most 9 digits: always fits in 32 bits
            acc = acc * 10u + static_cast<unsigned>(t[i] - '0');
            ++i;
        }
        if (i == start || acc == 0) return false;
        v = static_cast<unsigned>(acc);
        return true;
    };
    auto expect = [&](char c) noexcept {
        if (i >= t.size() || t[i] != c) return false;
        ++i;
        return true;
    };
    LineRef r;
    if (!expect('S') || !number(r.source)) return false;
    const std::size_t gap = i;
    while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) ++i;
    if (i == gap || !expect('L') || !number(r.first)) return false;
    r.last = r.first;
    if (i < t.size()) {
        if (!expect('-') || !expect('L') || !number(r.last)) return false;
    }
    if (i != t.size() || r.last < r.first) return false;
    out = r;
    return true;
}

namespace {
std::string sha_hex(const std::vector<std::uint8_t>& v) { return rc::to_hex(salix::datapacket::sha256(v)); }
std::string trim_copy(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\n')) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}
} // namespace

OperatorSession::OperatorSession(OperatorConfig config, OperatorHooks hooks, core::InferenceWorker* worker,
                                 std::ostream& out, std::atomic<bool>& cancel)
    : cfg_(std::move(config)), hooks_(std::move(hooks)), worker_(worker), out_(out), cancel_(cancel),
      ledger_persistent_(!cfg_.ledger_dir.empty()) {}

void OperatorSession::journal(const std::string& kind, const std::string& fields) {
    if (hooks_.journal) hooks_.journal(kind, fields);
}

bool OperatorSession::start(std::string& error) {
    if (!ledger_persistent_) return true;
    std::string err;
    if (!rc::load_ledger(cfg_.ledger_dir, ledger_, err)) {
        error = "[Nanshe] request ledger refused (" + err + "); fix or move " + rc::kLedgerFileName + " in the evidence folder";
        return false;
    }
    if (ledger_.size())
        out_ << "[Nanshe] request ledger: " << ledger_.size() << " request(s) loaded from the evidence folder\n";
    return true;
}

bool OperatorSession::add_local(const std::string& arg) {
        if (local_sources.size() >= kMaxStagedSources) { out_ << "[Nanshe] at most " << kMaxStagedSources << " local files; /forget first\n"; return false; }
        LocalSource ls;
        const std::string why = admit_local_source(arg, cfg_.source_root, ls);
        if (!why.empty()) { out_ << "[Nanshe] cannot add " << arg << ": " << why << "\n"; return false; }
        for (const auto& x : local_sources) if (x.path == ls.path) { out_ << "[Nanshe] already added: " << ls.label << "\n"; return false; }
        out_ << "[Nanshe] added [" << (local_sources.size() + 1) << "] " << ls.label << " (" << nanshe::bicp::modality_name(ls.modality) << ", "
                  << ls.bytes.size() << " bytes, sha256 " << nanshe::bicp::hex(ls.digest, 16) << "...)\n";
        journal("source_add", "\"label\":\"" + json_escape(ls.label) + "\",\"modality\":\"" + nanshe::bicp::modality_name(ls.modality) +
                                    "\",\"bytes\":" + std::to_string(ls.bytes.size()) + ",\"sha256\":\"" + nanshe::bicp::hex(ls.digest) + "\"");
        local_sources.push_back(std::move(ls));
        return true;
}

bool OperatorSession::issue_manifest_file(const std::string& arg) {
        std::string path;
        const std::string why = resolve_in_root(arg, cfg_.source_root, false, path);
        if (!why.empty()) { out_ << "[Nanshe] cannot read manifest " << arg << ": " << why << "\n"; return false; }
        std::string text;
        if (!read_bounded(nanshe::core::utf8_path(path), rc::kMaxManifestTextBytes, text)) { out_ << "[Nanshe] manifest " << arg << " is unreadable or larger than 64 KiB\n"; return false; }
        rc::ResearchRequest req;
        std::string err;
        if (!rc::parse_manifest(text, req, err)) { out_ << "[Nanshe] manifest " << arg << " refused: " << err << "\n"; return false; }
        const auto d = rc::manifest_digest(req);
        if (ledger_.find(d)) return true;
        if (ledger_persistent_ && !rc::record_issue(cfg_.ledger_dir, req, err)) { out_ << "[Nanshe] manifest " << arg << " not recorded: " << err << "\n"; return false; }
        if (!ledger_.issue(req, err)) { out_ << "[Nanshe] manifest " << arg << " refused: " << err << "\n"; return false; }
        out_ << "[Nanshe] request bound from " << nanshe::bicp::sanitize_label(arg) << ": manifest " << req.manifest_id << " correlation " << req.correlation
                  << " sha256 " << rc::to_hex(d) << "\n";
        journal("request_bound", "\"manifest\":" + std::to_string(req.manifest_id) + ",\"correlation\":" + std::to_string(req.correlation) +
                                       ",\"manifest_sha256\":\"" + rc::to_hex(d) + "\"");
        return true;
}

bool OperatorSession::import_consignment(const std::string& folder_arg) {
        std::string folder;
        const std::string why = resolve_in_root(folder_arg, cfg_.source_root, true, folder);
        if (!why.empty()) { out_ << "[Nanshe] cannot import " << folder_arg << ": " << why << "\n"; return false; }
        const std::string label = nanshe::core::path_utf8(nanshe::core::utf8_path(folder).filename());
        rc::FolderConsignmentSource src(folder, label);
        cancel_.store(false);
        const nanshe::core::SteadyMonoClock intake_clock;
        const auto r = rc::intake(src, ledger_, intake_clock, cancel_);
        out_ << "[Nanshe] consignment " << label << ": " << rc::outcome_name(r.outcome);
        if (r.error != rc::IntakeError::None) out_ << " (" << rc::intake_error_name(r.error) << ")";
        out_ << " - " << r.detail << "\n";
        if (r.retries) out_ << "[Nanshe]   transient read retries: " << r.retries << "\n";
        for (const auto& a : r.admitted)
            out_ << (r.outcome == rc::IntakeOutcome::AlreadyAdmitted ? "[Nanshe]   previously admitted item " : "[Nanshe]   admitted item ") << a.id << " " << a.source << " (" << a.mime << ", " << a.payload.size() << " bytes, sha256 "
                      << rc::to_hex(a.sha256).substr(0, 16) << "...)\n";
        for (const auto& n : r.not_admitted)
            out_ << "[Nanshe]   not admitted item " << n.id << " " << n.source << ": " << n.state << " " << n.reason
                      << (n.detail.empty() ? "" : " - " + n.detail) << "\n";
        if (r.outcome == rc::IntakeOutcome::Admitted || r.outcome == rc::IntakeOutcome::Partial)
            out_ << "[Nanshe]   approved by " << r.report.approver << "; inspector: " << r.report.inspector
                      << "\n[Nanshe]   items are passive data for /staged; nothing in them is followed or run.\n";
        out_ << "[Nanshe] receipt:\n" << r.receipt;
        std::string fields = "\"label\":\"" + json_escape(label) + "\",\"outcome\":\"" + rc::outcome_name(r.outcome) + "\",\"error\":\"" +
                             rc::intake_error_name(r.error) + "\",\"manifest\":" + std::to_string(r.manifest_id) + ",\"correlation\":" +
                             std::to_string(r.correlation) + ",\"admitted\":" +
                             std::to_string(r.outcome == rc::IntakeOutcome::AlreadyAdmitted ? std::size_t{0} : r.admitted.size()) + ",\"not_admitted\":" +
                             std::to_string(r.not_admitted.size()) + ",\"retries\":" + std::to_string(r.retries) + ",\"receipt\":\"" + json_escape(r.receipt) + "\"";
        journal("consignment_import", fields);
        const bool fresh = r.outcome == rc::IntakeOutcome::Admitted || r.outcome == rc::IntakeOutcome::Partial;
        if (fresh || r.outcome == rc::IntakeOutcome::AlreadyAdmitted) imported_reports_[r.manifest_sha256] = r.report_packet_sha256;
        if (fresh && ledger_persistent_) {
            std::string err;
            if (!rc::record_admission(cfg_.ledger_dir, r.manifest_sha256, r.fingerprint, err))
                out_ << "[Nanshe] WARNING: admission not saved to the request ledger (" << err << "); a later session may admit it again\n";
        }
        bool loaded = false;
        for (const auto& c : consigned) loaded = loaded || c.fingerprint == r.fingerprint;
        if ((fresh || r.outcome == rc::IntakeOutcome::AlreadyAdmitted) && !r.admitted.empty() && !loaded) {
            consigned.push_back(r);
            if (r.outcome == rc::IntakeOutcome::AlreadyAdmitted) out_ << "[Nanshe]   verified items loaded again for reading in this session\n";
        }
        return fresh || r.outcome == rc::IntakeOutcome::AlreadyAdmitted;
}

bool OperatorSession::check_acknowledgement(const std::string& file_arg) {
        std::string path;
        const std::string why = resolve_in_root(file_arg, cfg_.source_root, false, path);
        if (!why.empty()) { out_ << "[Nanshe] cannot read acknowledgement " << file_arg << ": " << why << "\n"; return false; }
        std::string bytes;
        if (!read_bounded(nanshe::core::utf8_path(path), 64 + 96 + rc::kMaxAckTextBytes, bytes)) {
            out_ << "[Nanshe] acknowledgement " << file_arg << " is unreadable or too large\n";
            return false;
        }
        const std::string name = nanshe::core::path_utf8(nanshe::core::utf8_path(path).filename());
        rc::Ack a;
        std::string err;
        if (!rc::decode_ack_packet(std::vector<std::uint8_t>(bytes.begin(), bytes.end()), a, err)) {
            out_ << "[Nanshe] acknowledgement " << nanshe::bicp::sanitize_label(name) << " refused: " << err << "\n";
            journal("vccc_ack", "\"file\":\"" + json_escape(nanshe::bicp::sanitize_label(name)) + "\",\"verdict\":\"refused\",\"error\":\"" + json_escape(err) + "\"");
            return false;
        }
        rc::Digest md{};
        std::optional<rc::Digest> imported;
        if (rc::from_hex(a.manifest_sha256, md)) {
            const auto it = imported_reports_.find(md);
            if (it != imported_reports_.end()) imported = it->second;
        }
        const auto c = rc::check_ack(a, name, ledger_, imported);
        out_ << "[Nanshe] VCCC acknowledgement " << nanshe::bicp::sanitize_label(name) << ": " << rc::ack_verdict_name(c.verdict) << " - " << c.detail << "\n";
        if (c.verdict != rc::AckVerdict::Mismatch) {
            out_ << "[Nanshe]   VCCC says: " << a.outcome << " (accepted=" << a.accepted << " rejected=" << a.rejected << " indeterminate="
                 << a.indeterminate << "), approver " << a.approver << "; detail: " << a.detail << "\n";
            if (a.outcome == "delivered")
                out_ << "[Nanshe]   delivery " << a.delivery << ": "
                     << (imported ? "report digest matches the delivery imported in this session"
                                  : std::string("not imported in this session; /consignment import its delivery folder to verify and read it"))
                     << "\n";
            if (c.verdict == rc::AckVerdict::Bound && !c.request_is_nanshe_rcm)
                out_ << "[Nanshe]   note: VCCC received this request in another form than Nanshe's .rcm file\n";
        }
        out_ << "[Nanshe]   an acknowledgement is VCCC's status statement only: it admits nothing and is not authentication.\n";
        journal("vccc_ack", "\"file\":\"" + json_escape(nanshe::bicp::sanitize_label(name)) + "\",\"verdict\":\"" + rc::ack_verdict_name(c.verdict) +
                                "\",\"outcome\":\"" + json_escape(a.outcome) + "\",\"manifest\":" + std::to_string(a.manifest_id) + ",\"correlation\":" +
                                std::to_string(a.correlation) + ",\"report_matches_import\":" + (imported && c.verdict == rc::AckVerdict::Bound ? "true" : "false"));
        return c.verdict == rc::AckVerdict::Bound;
}

int OperatorSession::run_staged(const std::string& question) {
        if (!worker_) { out_ << cfg_.no_model_message << "\n"; return 3; }
        nanshe::bicp::SourceSet set;
        std::vector<std::string> paths;                     // local path per SourceId, "" = research
        for (const auto& ls : local_sources) {
            const auto e = set.admit(ls.modality, ls.label, "local file", ls.bytes);
            if (e != nanshe::bicp::Error::None) { out_ << "[Nanshe] skipped " << ls.label << ": " << nanshe::bicp::error_name(e) << "\n"; continue; }
            paths.push_back(ls.path);
        }
        const std::vector<ResearchSnapshot> research = hooks_.research_sources ? hooks_.research_sources() : std::vector<ResearchSnapshot>{};
        for (const auto& rs : research) {
            // Already admitted through the DataPacket reading lane: derived page text, cited by
            // its own line ranges plus URL and retrieval digest. Never re-fetched here. The
            // snapshot is the length-preserving model-safe form of that text (control-token
            // prefixes and control bytes neutralised), so its line ranges match the page text.
            std::string text = rs.text;              // the caller supplies the model-safe derived text
            if (text.size() > kLocalSourceLimit) {
                text.resize(nanshe::core::utf8_floor(text, static_cast<std::size_t>(kLocalSourceLimit)));
                out_ << "[Nanshe] note: fetched source [" << rs.number << "] is read from its first 128 KiB only\n";
            }
            const auto e = set.admit(nanshe::bicp::Modality::PassiveResearchText, rs.title.empty() ? rs.host : rs.title,
                                     rs.final_url + " (fetched " + rs.fetched_utc + ", sha256 " + rs.digest_hex.substr(0, 16) + "...)", std::move(text));
            if (e != nanshe::bicp::Error::None) { out_ << "[Nanshe] skipped fetched source [" << rs.number << "]: " << nanshe::bicp::error_name(e) << "\n"; continue; }
            paths.emplace_back();
        }
        for (const auto& c : consigned) {
            if (!c.not_admitted.empty())
                out_ << "[Nanshe] note: consignment " << c.manifest_id << " was partial: " << c.not_admitted.size()
                          << " requested item(s) were not admitted by VCCC and are not part of this answer\n";
            const std::size_t before = set.size();
            for (const auto& note : rc::admit_to_sources(c, set)) out_ << "[Nanshe] consignment " << c.manifest_id << ": " << note << "\n";
            for (std::size_t k = before; k < set.size(); ++k) paths.emplace_back();   // immutable, verified snapshots
        }
        if (set.size() == 0) { out_ << cfg_.nothing_to_read << "\n"; return 3; }
        nanshe::bicp::TaskBudget budget;
        budget.max_calls = cfg_.staged_max_calls;
        budget.deadline_ms = cfg_.staged_deadline_ms;
        budget.max_answer_bytes = std::min<std::uint64_t>(cfg_.max_answer_bytes, 65536);
        nanshe::bicp::WorkerStageRunner runner(*worker_, hooks_.pressure ? &hooks_.pressure : nullptr);
        nanshe::bicp::Pipeline pipeline(set, runner, clock_, budget);
        nanshe::bicp::TaskHooks hooks;
        hooks.still_current = [&](const nanshe::bicp::SourceSnapshot& snap) {
            const std::string& path = paths[snap.id - 1];
            if (path.empty()) return true;                  // immutable research snapshot
            std::string now;
            return read_bounded(nanshe::core::utf8_path(path), kLocalSourceLimit, now) && nanshe::bicp::sha256(now) == snap.digest;
        };
        hooks.pressure = [&]() { return hooks_.pressure && hooks_.pressure(); };
        std::uint64_t stage_t0 = now();
        hooks.plan = [&](const std::string& line) { out_ << "[Nanshe] staged plan: " << line << "\n"; stage_t0 = now(); };
        hooks.stage_done = [&](const nanshe::bicp::StageReport& rep) {
            const auto& r = rep.result;
            out_ << "[Nanshe] stage " << rep.id << " " << nanshe::bicp::phase_name(rep.phase) << " " << rep.target << ": outcome="
                      << nanshe::core::outcome_name(r.outcome) << " stop=" << nanshe::core::stop_reason_name(r.stop) << " prompt_tokens="
                      << r.counters.prompt_tokens << " sampled=" << r.counters.sampled;
            if (rep.phase != nanshe::bicp::Phase::Synthesize) out_ << " notes=" << rep.accepted << " refused_lines=" << rep.rejected;
            if (rep.store_error != nanshe::bicp::Error::None) out_ << " rejected=" << nanshe::bicp::error_name(rep.store_error);
            out_ << " (" << (now() - stage_t0) << " ms)\n";
            if (cfg_.show_plan && !r.plan.empty()) out_ << "[Nanshe]   " << r.plan << "\n";
            stage_t0 = now();
        };
        cancel_.store(false);
        const auto r = pipeline.run({question, cfg_.model_label}, cancel_, hooks);
        using nanshe::core::TurnOutcome;
        if (r.outcome == TurnOutcome::Refused) out_ << "[Nanshe] staged task refused: " << nanshe::bicp::error_name(r.error) << "\n";
        else if (!r.answer.empty()) {
            out_ << (r.evidence_table ? "[Nanshe] staged result (deterministic evidence table, not a model answer):\n"
                                           : "[Nanshe] staged answer (local model, " + std::to_string(r.used.calls) + " separate calls; NOT fact-verified):\n")
                      << r.answer << "\n";
        }
        if (r.outcome == TurnOutcome::Partial)
            out_ << "[Nanshe] PARTIAL ANSWER: not every selected segment was read completely, or the final call stopped early; see coverage below.\n";
        else if (r.outcome == TurnOutcome::Cancelled)
            out_ << "[Nanshe] CANCELLED: the text above is not a finished answer.\n";
        else if (r.outcome == TurnOutcome::Failed)
            out_ << "[Nanshe] staged task FAILED: " << nanshe::bicp::error_name(r.error) << " (no checked evidence to answer from)\n";
        for (const auto& q : r.qualifications) out_ << "[Nanshe] note: " << q << "\n";
        if (!r.unverified_citations.empty()) {
            out_ << "[Nanshe] WARNING: citation label(s) in the answer do not match any span read in this task:";
            for (const auto& c : r.unverified_citations) out_ << " [" << c << "]";
            out_ << "\n";
        }
        out_ << "Sources:\n";
        for (const auto& sp : set.all()) {
            std::string read, missing;
            for (const auto& u : r.units) {
                if (u.unit.source != sp->id) continue;
                const std::string label = nanshe::bicp::span_label(set, u.unit.core).substr(std::to_string(sp->id).size() + 2);
                if (u.state == nanshe::bicp::UnitState::Read) read += (read.empty() ? "" : ", ") + label;
                else missing += (missing.empty() ? "" : ", ") + label + " (" + (u.note.empty() ? nanshe::bicp::unit_state_name(u.state) : u.note) + ")";
            }
            out_ << "  [S" << sp->id << "] " << sp->label << " (" << nanshe::bicp::modality_name(sp->modality) << ", " << sp->line_count()
                      << " lines, sha256 " << nanshe::bicp::hex(sp->digest, 16) << "...) " << sp->origin << "\n      read: " << (read.empty() ? "nothing" : read) << "\n";
            if (!missing.empty()) out_ << "      not fully read: " << missing << "\n";
        }
        out_ << "[Nanshe] staged status: " << nanshe::bicp::describe_task(r) << "\n";
        const std::vector<std::uint8_t> qb(question.begin(), question.end());
        const std::vector<std::uint8_t> ab(r.answer.begin(), r.answer.end());
        std::string fields = "\"question_sha256\":\"" + sha_hex(qb) + "\",\"outcome\":\"" + nanshe::core::outcome_name(r.outcome) + "\",\"scope\":\"" +
                             nanshe::bicp::scope_name(r.scope) + "\",\"error\":\"" + nanshe::bicp::error_name(r.error) + "\",\"calls\":" + std::to_string(r.used.calls) +
                             ",\"rechecks\":" + std::to_string(r.used.rechecks) + ",\"prefill_tokens\":" + std::to_string(r.used.prefill) +
                             ",\"sampled\":" + std::to_string(r.used.samples) + ",\"units\":" + std::to_string(r.units.size()) +
                             ",\"evidence_table\":" + (r.evidence_table ? "true" : "false") + ",\"answer_bytes\":" + std::to_string(r.answer.size()) +
                             ",\"answer_sha256\":\"" + sha_hex(ab) + "\",\"elapsed_ms\":" + std::to_string(r.elapsed_ms);
        for (const auto& sp : set.all()) fields += ",\"source\":{\"id\":" + std::to_string(sp->id) + ",\"modality\":\"" + nanshe::bicp::modality_name(sp->modality) +
                                                   "\",\"sha256\":\"" + nanshe::bicp::hex(sp->digest) + "\",\"bytes\":" + std::to_string(sp->bytes.size()) + "}";
        if (hooks_.journal_answers) fields += ",\"question\":\"" + json_escape(question) + "\",\"answer\":\"" + json_escape(r.answer) + "\"";
        journal("staged", fields);
        // One logical exchange enters the conversation (never stage text, never an evidence
        // table), so ordinary follow-up turns can refer to it. Same worker FIFO, no inference.
        if (!r.evidence_table && !r.answer.empty() && (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial)) {
            std::string user = "(staged reading of";
            for (const auto& sp : set.all()) user += " S" + std::to_string(sp->id) + " " + sp->label + ";";
            user += ") " + question;
            user.resize(nanshe::core::utf8_floor(user, 1024));
            const auto t = worker_->submit_record(user, r.answer, r.outcome != TurnOutcome::Completed);
            const bool stored = t.status == nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted &&
                                t.result.get().code == nanshe::core::InferenceWorker::ResultCode::Completed;
            if (stored && hooks_.recorded) hooks_.recorded(user, r.answer, r.outcome != TurnOutcome::Completed);
            out_ << (stored ? "[Nanshe] conversation: this question and a bounded excerpt of the answer were added as one exchange; ask follow-ups normally.\n"
                                 : "[Nanshe] conversation: the staged answer could not be added to the conversation (history limits); follow-ups will not see it.\n");
        }
        last_staged_set = std::make_unique<nanshe::bicp::SourceSet>(std::move(set));
        last_staged_answer = r.evidence_table ? std::string() : r.answer;
        return r.outcome == TurnOutcome::Completed ? 0 : r.outcome == TurnOutcome::Partial ? 1 : 3;
}

bool OperatorSession::handle(const std::string& line) {
        if (line.rfind("/add ", 0) == 0) { add_local(trim_copy(line.substr(5))); return true; }
        if (line == "/files") {
            if (local_sources.empty()) out_ << "[Nanshe] no local files admitted (/add PATH)\n";
            for (std::size_t i = 0; i < local_sources.size(); ++i)
                out_ << "  [" << (i + 1) << "] " << local_sources[i].label << " (" << nanshe::bicp::modality_name(local_sources[i].modality) << ", "
                          << local_sources[i].bytes.size() << " bytes, sha256 " << nanshe::bicp::hex(local_sources[i].digest, 16) << "...)\n";
            return true;
        }
        if (line == "/forget") { local_sources.clear(); out_ << "[Nanshe] local files forgotten\n"; return true; }
        if (line.rfind("/request", 0) == 0) {
            std::istringstream in(line.substr(8));
            std::string sub;
            in >> sub;
            if (sub == "new") {
                std::string purpose;
                std::getline(in, purpose);
                purpose = trim_copy(purpose);
                const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
                rc::ResearchRequest d;
                d.manifest_id = now / 1000 * 10 + (++request_seq_ % 10);
                d.correlation = now * 10 + (request_seq_ % 10);
                d.purpose = purpose;
                draft = d;
                out_ << "[Nanshe] request draft: manifest " << d.manifest_id << " correlation " << d.correlation << "; /request add ITEMS, then /request issue\n";
            } else if (sub == "add" || sub == "accept") {
                if (!draft) { out_ << "[Nanshe] no draft: /request new PURPOSE first\n"; return true; }
                rc::RequestItem item;
                item.id = draft->items.empty() ? 1 : draft->items.back().id + 1;
                item.max_bytes = 256 * 1024;
                if (sub == "accept") {
                    std::size_t n = 0;
                    in >> n;
                    if (n == 0 || n > proposals.size()) { out_ << "[Nanshe] usage: /request accept N (see /request propose)\n"; return true; }
                    item.https = proposals[n - 1].https;
                    item.reference = proposals[n - 1].reference;
                    item.mime = proposals[n - 1].mime;
                } else {
                    std::string kind, more;
                    in >> kind >> item.reference >> item.mime;
                    item.https = kind == "https";
                    if (kind != "local" && kind != "https") { out_ << "[Nanshe] usage: /request add local|https REF MIME [MAX_BYTES] [sha256=HEX]\n"; return true; }
                    while (in >> more) {
                        rc::Digest pin{};
                        if (more.rfind("sha256=", 0) == 0 && rc::from_hex(more.substr(7), pin)) item.pinned = pin;
                        else if (more.find_first_not_of("0123456789") == std::string::npos && more.size() <= 7) item.max_bytes = static_cast<std::uint32_t>(std::stoul(more));
                        else { item.mime.clear(); break; }
                    }
                }
                auto next = *draft;
                next.items.push_back(item);
                std::string err;
                if (!rc::validate_request(next, err) && err.rfind("purpose", 0) != 0) { out_ << "[Nanshe] item refused: " << err << "\n"; return true; }
                draft = next;
                out_ << "[Nanshe] draft item " << item.id << ": " << item.source_key() << " " << item.mime << " max " << item.max_bytes << " bytes"
                          << (item.https ? " (https: VCCC M01 records it but never fetches it)" : "") << "\n";
            } else if (sub == "propose") {
                proposals = rc::parse_need_proposals(last_staged_answer);
                if (proposals.empty()) out_ << "[Nanshe] no NEED proposals in the last staged answer\n";
                for (std::size_t i = 0; i < proposals.size(); ++i)
                    out_ << "  [" << (i + 1) << "] " << (proposals[i].https ? "https " : "local ") << proposals[i].reference << " " << proposals[i].mime
                              << "  (untrusted model proposal; /request accept " << (i + 1) << " to add it)\n";
            } else if (sub == "show" || sub == "issue") {
                if (!draft) { out_ << "[Nanshe] no draft: /request new PURPOSE first\n"; return true; }
                std::string err;
                if (!rc::validate_request(*draft, err)) { out_ << "[Nanshe] draft is not valid yet: " << err << "\n"; return true; }
                const std::string text = rc::canonical_manifest(*draft);
                const std::string hex = rc::to_hex(rc::manifest_digest(*draft));
                out_ << text << "[Nanshe] manifest-sha256 " << hex << "\n";
                if (sub == "issue") {
                    if (ledger_.find(rc::manifest_digest(*draft))) { out_ << "[Nanshe] cannot issue: this exact manifest was already issued\n"; return true; }
                    std::string saved;
                    if (ledger_persistent_) {
                        if (!rc::record_issue(cfg_.ledger_dir, *draft, err)) { out_ << "[Nanshe] cannot issue: " << err << "\n"; return true; }
                        saved = cfg_.ledger_dir + "/" + rc::manifest_file_name(*draft);
                    } else if (!cfg_.manifest_dir.empty()) {
                        // No ledger file: write only the manifest, refusing to replace a different one.
                        const std::filesystem::path m = nanshe::core::utf8_path(cfg_.manifest_dir) / rc::manifest_file_name(*draft);
                        std::error_code ec;
                        if (std::filesystem::exists(std::filesystem::symlink_status(m, ec))) { out_ << "[Nanshe] cannot issue: " << m.filename().string() << " already exists\n"; return true; }
                        std::ofstream f(m, std::ios::binary);
                        f << text;
                        f.flush();
                        if (!f) { out_ << "[Nanshe] cannot issue: the manifest file could not be written\n"; return true; }
                        saved = m.string();
                    }
                    if (!ledger_.issue(*draft, err)) { out_ << "[Nanshe] cannot issue: " << err << "\n"; return true; }
                    out_ << "[Nanshe] issued. Nanshe never approves its own request: a VCCC operator must review it and approve exactly\n"
                              << "[Nanshe] this digest, e.g. vccc_consign run <manifest> --approve " << hex << " --approver <name> ...\n";
                    if (!saved.empty() && ledger_persistent_) out_ << "[Nanshe] manifest and request ledger entry written to the evidence folder: " << saved << "\n";
                    else if (!saved.empty()) out_ << "[Nanshe] manifest written: " << saved << " (the request is remembered for this session only)\n";
                    else out_ << "[Nanshe] note: no --evidence folder, so this request is remembered for this session only\n";
                    journal("request_issue", "\"manifest\":" + std::to_string(draft->manifest_id) + ",\"correlation\":" +
                                                   std::to_string(draft->correlation) + ",\"manifest_sha256\":\"" + hex + "\",\"items\":" +
                                                   std::to_string(draft->items.size()));
                    draft.reset();
                }
            } else if (sub == "list") {
                if (ledger_.size() == 0) out_ << "[Nanshe] no issued requests\n";
                for (const auto& d : ledger_.digests()) {
                    const auto* q = ledger_.find(d);
                    const auto st = ledger_.state(d);
                    out_ << "  manifest " << q->manifest_id << " correlation " << q->correlation << " items " << q->items.size() << " "
                              << (st == rc::RequestState::Admitted ? "admitted" : st == rc::RequestState::Refused ? "refused" : "issued, awaiting VCCC delivery")
                              << " sha256 " << rc::to_hex(d).substr(0, 16) << "...\n";
                }
            } else {
                out_ << "[Nanshe] usage: /request new|add|propose|accept|show|issue|list\n";
            }
            return true;
        }
        if (line.rfind("/consignment ack ", 0) == 0) { check_acknowledgement(trim_copy(line.substr(17))); return true; }
        if (line.rfind("/consignment import ", 0) == 0) {
            std::istringstream in(line.substr(20));
            std::string folder, manifest;
            in >> folder >> manifest;
            if (!manifest.empty() && !issue_manifest_file(manifest)) return true;
            import_consignment(folder);
            return true;
        }
        if (line == "/consignments") {
            if (consigned.empty()) out_ << "[Nanshe] no admitted consignments\n";
            for (const auto& c : consigned) {
                out_ << "  consignment " << c.manifest_id << "/" << c.correlation << " " << rc::outcome_name(c.outcome) << ", approved by "
                          << c.report.approver << ":\n";
                for (const auto& a : c.admitted) out_ << "    item " << a.id << " " << a.source << " (" << a.mime << ", " << a.payload.size() << " bytes)\n";
            }
            return true;
        }
        if (line == "/consignment forget") { consigned.clear(); out_ << "[Nanshe] consignment items will no longer be read (admission records are kept)\n"; return true; }
        if (line.rfind("/show ", 0) == 0) {
            // Exact lines from the last staged task's snapshots, to check a citation such as [S2 L4-L9].
            LineRef ref;
            const bool parsed = parse_line_ref(trim_copy(line.substr(6)), ref);
            const unsigned src = ref.source, a = ref.first, b = ref.last;
            if (!last_staged_set) { out_ << "[Nanshe] no staged task yet (/staged QUESTION)\n"; return true; }
            const auto* snap = parsed ? last_staged_set->find(src) : nullptr;
            if (!parsed || !snap || b > snap->line_count() || b - a > 200) {
                out_ << "[Nanshe] usage: /show S<n> L<a>[-L<b>] (at most 200 lines, from the last staged task)\n";
                return true;
            }
            out_ << "[S" << src << "] " << snap->label << " (sha256 " << nanshe::bicp::hex(snap->digest, 16) << "..., exact admitted bytes):\n"
                      << nanshe::bicp::render_lines(*snap, last_staged_set->lines(src, a, b), "  ");
            return true;
        }
        if (line.rfind("/staged ", 0) == 0 || line.rfind("/bicp ", 0) == 0) {
            run_staged(trim_copy(line.substr(line.find(' ') + 1)));
            return true;
        }
        return false;
}

const char* OperatorSession::help_text() {
    return
        "  /add [cxx:|md:|text:]PATH  admit one local file (under the source root) for staged reading\n"
        "  /files | /forget       list or forget admitted local files\n"
        "  /show S<n> L<a>-L<b>   exact lines from the last staged task (check a citation)\n"
        "  /request new PURPOSE   start a VCCC research request (VCCC-RCM 1 manifest draft)\n"
        "  /request add local|https REF MIME [MAX_BYTES] [sha256=HEX]   add one item\n"
        "  /request propose | /request accept N   untrusted NEED proposals from the last staged answer\n"
        "  /request show | /request issue | /request list\n"
        "  /consignment import FOLDER [MANIFEST]   verify a VCCC delivery (read-only) and admit its text items\n"
        "  /consignment ack FILE  read VCCC's ack-<m>-<c>.sdp1 status (admits nothing)\n"
        "  /consignments | /consignment forget\n"
        "  /staged QUESTION       staged multi-source answer with exact line citations\n";
}

} // namespace nanshe::operator_session
