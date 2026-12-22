// nanshe-research: portable operator CLI for Nanshe's local model with explicit, user-initiated
// online research (M01). Reuses the existing GraniteConversationEngine (Granite 3.3 / Qwen4,
// CPU or bounded CUDA layers) - no second inference engine, router or agent.
//
// Default OFFLINE. Network activity happens only after `/online on` (or --online) AND an
// explicit /search, /open or /read command. Retrieved text is untrusted data: it is shown,
// summarised and cited, never executed, and it grants no tool, file or command authority.
#include <cli/LiveReadingPort.h>
#include <net/LiveFetcher.h>
#include <research/GroundedPrompt.h>
#include <research/HtmlText.h>
#include <research/ResearchSession.h>
#include <research/SearchProvider.h>
#include <core/GenerationOutcome.h>
#include <core/GenerationTurn.h>
#include <core/InferencePlanner.h>
#include <core/ResourceGovernor.h>
#include <datapacket/MonotonicClock.h>
#include <datapacket/Sha256.h>
#include <bicp/Bicp.h>
#include <consignment/Consignment.h>
#if NANSHE_RESEARCH_WITH_MODEL
#include <bicp/WorkerStageRunner.h>
#include <core/InferenceWorker.h>
#include <core/InferenceFailure.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#endif
#include <atomic>
#include <chrono>
#include <csignal>
#include <functional>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {
std::atomic<bool> g_cancel{false};
#if defined(_WIN32)
BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) { g_cancel.store(true); return TRUE; }
    return FALSE;
}
#else
extern "C" void on_sigint(int) { g_cancel.store(true); }
#endif

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::string json_escape(const std::string& s) {
    std::string o;
    for (const unsigned char c : s) {
        switch (c) {
        case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break; case '\r': o += "\\r"; break; case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o.push_back(static_cast<char>(c));
        }
    }
    return o;
}
std::string sha_hex(const std::vector<std::uint8_t>& v) { return nanshe::research::hex_digest(salix::datapacket::sha256(v)); }

// Evidence journal: JSON lines. Records operations, categories, timings, URLs, byte counts and
// SHA-256 digests; never credentials. Chat prompts, search queries, questions and answers are
// recorded as text only with --evidence-answers (otherwise only their digests/lengths).
class Journal {
public:
    bool open(const std::string& dir, bool answers) {
        answers_ = answers;
        dir_ = dir;
        const std::string name = dir + "/nanshe-research-" + std::to_string(std::time(nullptr)) + ".jsonl";
        out_.open(name, std::ios::out | std::ios::app | std::ios::binary);
        path_ = name;
        return static_cast<bool>(out_);
    }
    bool enabled() const { return static_cast<bool>(out_); }
    bool answers() const { return answers_; }
    const std::string& path() const { return path_; }
    const std::string& dir() const { return dir_; }
    void write(const std::string& kind, const std::string& fields) {
        if (!out_) return;
        out_ << "{\"utc\":\"" << nanshe::research::utc_iso8601(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count())) << "\",\"event\":\"" << kind << "\"" << (fields.empty() ? "" : ",") << fields << "}\n";
        out_.flush();
    }
private:
    std::ofstream out_;
    std::string path_, dir_;
    bool answers_ = false;
};

struct Options {
    std::string model, profile = "granite", provider = "wikipedia", lang = "en", evidence, ca_file;
    int gpu_layers = 0;
    bool online = false, evidence_answers = false;
    bool legacy_budget = false, show_plan = false, require_known_memory = false;
    std::uint64_t max_answer_bytes = 65536;
    std::uint32_t thread_ceiling = 4;
    std::uint64_t turn_deadline_ms = 0;        // 0 = planner default per intent
    // Staged multi-source reading (BICP): explicitly named local files under one root.
    std::vector<std::string> sources;
    std::string source_root;                   // default: the current directory
    std::uint32_t staged_max_calls = 6;
    std::uint64_t staged_deadline_ms = 180000;
    std::string staged_ask;                    // one-shot: run one staged question, then exit
    // Offline VCCC consignments: delivered folders (and the manifests Nanshe issued for them).
    std::vector<std::string> consignments;
    std::vector<std::string> manifests;
};

// Resolves an operator-named path strictly inside the source root (every link resolved; the
// named entry itself must not be a link). Returns an error, or "" with `out` set.
std::string resolve_in_root(const std::string& arg, const std::string& root_opt, bool want_dir, std::string& out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::canonical(root_opt.empty() ? fs::current_path(ec) : fs::path(root_opt), ec);
    if (ec) return "source root is not accessible";
    fs::path p(arg);
    if (p.is_relative()) p = root / p;
    const auto ls = fs::symlink_status(p, ec);
    if (ec || !fs::exists(ls)) return "not found";
    if (fs::is_symlink(ls)) return "symbolic links are not followed";
    const fs::path canon = fs::canonical(p, ec);
    if (ec) return "not accessible";
    const fs::path rel = canon.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") return "outside the source root (" + root.string() + ")";
    if (want_dir ? !fs::is_directory(canon, ec) : !fs::is_regular_file(canon, ec)) return want_dir ? "not a folder" : "not a regular file";
    out = canon.string();
    return {};
}

// An operator-selected local file, admitted as an immutable snapshot (exact bytes + digest).
struct LocalSource {
    std::string path;                          // canonical path, used only to detect changes
    std::string label;
    nanshe::bicp::Modality modality = nanshe::bicp::Modality::PlainText;
    std::string bytes;
    nanshe::bicp::Digest digest{};
};
constexpr std::uint64_t kLocalSourceLimit = 128 * 1024;
constexpr std::size_t kMaxStagedSources = 8;

bool read_bounded(const std::filesystem::path& p, std::uint64_t limit, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(static_cast<std::size_t>(limit + 1), '\0');
    f.read(out.data(), static_cast<std::streamsize>(limit + 1));
    out.resize(static_cast<std::size_t>(f.gcount()));
    return !f.bad() && out.size() <= limit;
}

// Admission rules: path given by the operator, inside the source root after resolving every
// link, a regular file that is not itself a symbolic link, at most 128 KiB, and UTF-8 text
// that passes BICP snapshot admission. No directory scanning, globbing or following of links.
std::string admit_local_source(const std::string& arg, const std::string& root_opt, LocalSource& out) {
    namespace fs = std::filesystem;
    std::string spec = arg;
    std::optional<nanshe::bicp::Modality> forced;
    for (const auto& pre : {std::make_pair("cxx:", nanshe::bicp::Modality::CxxText), std::make_pair("md:", nanshe::bicp::Modality::Markdown),
                            std::make_pair("text:", nanshe::bicp::Modality::PlainText)})
        if (spec.rfind(pre.first, 0) == 0) { forced = pre.second; spec = spec.substr(std::strlen(pre.first)); }
    if (spec.empty()) return "no path given";
    std::error_code ec;
    const fs::path root = fs::canonical(root_opt.empty() ? fs::current_path(ec) : fs::path(root_opt), ec);
    if (ec) return "source root is not accessible";
    fs::path p(spec);
    if (p.is_relative()) p = root / p;
    const auto ls = fs::symlink_status(p, ec);
    if (ec || !fs::exists(ls)) return "file not found";
    if (fs::is_symlink(ls)) return "symbolic links are not followed";
    const fs::path canon = fs::canonical(p, ec);
    if (ec) return "file not accessible";
    const fs::path rel = canon.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") return "outside the source root (" + root.string() + ")";
    if (!fs::is_regular_file(canon, ec)) return "not a regular file";
    const auto size = fs::file_size(canon, ec);
    if (ec || size > kLocalSourceLimit) return "larger than 128 KiB";
    std::string bytes;
    if (!read_bounded(canon, kLocalSourceLimit, bytes)) return "cannot read (or grew past 128 KiB)";
    const auto modality = forced ? *forced : nanshe::bicp::modality_from_name(canon.filename().string());
    nanshe::bicp::SourceSet probe;
    const auto e = probe.admit(modality, canon.filename().string(), "local file", bytes);
    if (e != nanshe::bicp::Error::None) return std::string("refused: ") + nanshe::bicp::error_name(e);
    out.path = canon.string();
    out.label = nanshe::bicp::sanitize_label(canon.filename().string());
    out.modality = modality;
    out.digest = probe.find(1)->digest;
    out.bytes = std::move(bytes);
    return {};
}
struct TurnReport {
    bool ok = false;                 // useful text to show (Completed, Partial, or labelled Cancelled prefix)
    std::string answer, error, plan;
    nanshe::core::GenerationResult result{};
};
// Plain-language reason for a non-Completed outcome (shared core wording).
std::string outcome_note(const nanshe::core::GenerationResult& r) { return nanshe::core::operator_outcome_note(r); }
std::string typed_json(const nanshe::core::GenerationResult& r) {
    using namespace nanshe::core;
    const auto& c = r.counters;
    return std::string(",\"outcome\":\"") + outcome_name(r.outcome) + "\",\"stop\":\"" + stop_reason_name(r.stop) +
           "\",\"check\":\"" + structure_check_name(r.check) + "\",\"intent\":\"" + intent_name(r.intent) +
           "\",\"backend\":\"" + backend_kind_name(r.backend) + "\",\"prompt_tokens\":" + std::to_string(c.prompt_tokens) +
           ",\"sampled\":" + std::to_string(c.sampled) + ",\"accepted\":" + std::to_string(c.accepted) +
           ",\"emitted\":" + std::to_string(c.emitted) + ",\"slices\":" + std::to_string(c.slices) +
           ",\"body_bytes\":" + std::to_string(c.body_bytes) + ",\"continuation_declined\":\"" + stop_reason_name(r.continuation_declined) +
           "\",\"history\":\"" + (r.history_committed ? (r.history_excerpted ? "committed-excerpt" : "committed") : "not-committed") + "\"";
}
void usage() {
    std::cout <<
        "usage: nanshe-research [--model MODEL.gguf] [--profile granite|qwen] [--gpu-layers N]\n"
        "                       [--provider wikipedia|brave] [--lang en] [--online]\n"
        "                       [--evidence DIR [--evidence-answers]] [--ca-file PEM]\n"
        "                       [--legacy-budget] [--max-answer-bytes N] [--threads N]\n"
        "                       [--require-known-memory] [--show-plan] [--turn-deadline-ms N]\n"
        "                       [--source [cxx:|md:|text:]PATH]... [--source-root DIR]\n"
        "                       [--staged-max-calls 2..6] [--staged-deadline-ms N] [--staged-ask QUESTION]\n"
        "                       [--manifest FILE]... [--consignment FOLDER]...\n"
        "Answers are planned automatically per turn (bounded adaptive budget, same-turn\n"
        "continuation, typed stop reasons). --legacy-budget restores the fixed 128-token turn.\n"
        "Starts OFFLINE unless --online is given. Brave needs NANSHE_BRAVE_API_KEY or\n"
        "NANSHE_BRAVE_API_KEY_FILE (the token is never printed or logged).\n";
}
void help() {
    std::cout <<
        "[Nanshe] commands:\n"
        "  <text>                 chat with the local model (works offline)\n"
        "  /status                mode, provider, model and source count\n"
        "  /online on|off         allow or forbid network activity (default off)\n"
        "  /provider NAME [LANG]  wikipedia (keyless) or brave (token required)\n"
        "  /search QUERY          search the web with the provider (online only)\n"
        "  /results               show the last search results\n"
        "  /open N[,N,N]          fetch up to 3 selected results through DataPacket\n"
        "  /read https://...      fetch one explicitly approved https page\n"
        "  /sources               list fetched sources and provenance\n"
        "  /source N              show source N provenance and the start of its text\n"
        "  /ask QUESTION          grounded local-model answer from fetched sources\n"
        "  /clear                 forget fetched sources\n"
        "  /add [cxx:|md:|text:]PATH  admit one local file (under --source-root) for staged reading\n"
        "  /files                 list admitted local files\n"
        "  /forget                forget admitted local files\n"
        "  /show S<n> L<a>-L<b>   exact lines from the last staged task (check a citation)\n"
        "  /request new PURPOSE   start a VCCC research request (VCCC-RCM 1 manifest draft)\n"
        "  /request add local|https REF MIME [MAX_BYTES] [sha256=HEX]   add one item\n"
        "  /request propose | /request accept N   NEED lines from the last staged answer, as\n"
        "                         untrusted proposals; only an accepted proposal joins the draft\n"
        "  /request show | /request issue | /request list   canonical text, digest, issue\n"
        "  /consignment import FOLDER [MANIFEST]   verify a VCCC delivery (read-only, under\n"
        "                         --source-root) and admit its accepted text items\n"
        "  /consignments | /consignment forget      list or stop reading admitted items\n"
        "  /staged QUESTION       staged multi-source answer over admitted files and fetched\n"
        "                         sources: one bounded reading call per selected segment, at most\n"
        "                         two re-examinations, one synthesis; exact line citations\n"
        "  /exit                  quit\n"
        "Ctrl+C cancels a network operation, and stops model generation at the next token\n"
        "(the partial text is shown and labelled; a blocked backend call is not pre-empted).\n";
}
std::vector<unsigned> parse_numbers(const std::string& s) {
    std::vector<unsigned> out;
    std::string cur;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        const char c = i < s.size() ? s[i] : ',';
        if (c >= '0' && c <= '9') { cur.push_back(c); if (cur.size() > 3) return {}; }
        else if (c == ',' || c == ' ') { if (!cur.empty()) { out.push_back(static_cast<unsigned>(std::stoul(cur))); cur.clear(); } }
        else return {};
    }
    return out;
}
std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\n')) s.pop_back();
    std::size_t i = 0; while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}
} // namespace

int main(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](std::string& dst) { if (i + 1 >= argc) { usage(); std::exit(2); } dst = argv[++i]; };
        if (a == "--model") need(o.model);
        else if (a == "--profile") need(o.profile);
        else if (a == "--provider") need(o.provider);
        else if (a == "--lang") need(o.lang);
        else if (a == "--evidence") need(o.evidence);
        else if (a == "--ca-file") need(o.ca_file);
        else if (a == "--evidence-answers") o.evidence_answers = true;
        else if (a == "--online") o.online = true;
        else if (a == "--gpu-layers") { std::string v; need(v); o.gpu_layers = std::atoi(v.c_str()); }
        else if (a == "--legacy-budget") o.legacy_budget = true;
        else if (a == "--show-plan") o.show_plan = true;
        else if (a == "--require-known-memory") o.require_known_memory = true;
        else if (a == "--max-answer-bytes") {
            std::string v; need(v);
            const long long n = std::atoll(v.c_str());
            if (n < 256 || n > 65536) { std::cerr << "--max-answer-bytes must be 256..65536\n"; return 2; }
            o.max_answer_bytes = static_cast<std::uint64_t>(n);
        }
        else if (a == "--turn-deadline-ms") {
            std::string v; need(v);
            const long long n = std::atoll(v.c_str());
            if (n < 100 || n > 180000) { std::cerr << "--turn-deadline-ms must be 100..180000\n"; return 2; }
            o.turn_deadline_ms = static_cast<std::uint64_t>(n);
        }
        else if (a == "--threads") {
            std::string v; need(v);
            const int n = std::atoi(v.c_str());
            if (n < 1 || n > 64) { std::cerr << "--threads must be 1..64\n"; return 2; }
            o.thread_ceiling = static_cast<std::uint32_t>(n);
        }
        else if (a == "--source") { std::string v; need(v); o.sources.push_back(v); }
        else if (a == "--source-root") need(o.source_root);
        else if (a == "--consignment") { std::string v; need(v); o.consignments.push_back(v); }
        else if (a == "--manifest") { std::string v; need(v); o.manifests.push_back(v); }
        else if (a == "--staged-ask") need(o.staged_ask);
        else if (a == "--staged-max-calls") {
            std::string v; need(v);
            const int n = std::atoi(v.c_str());
            if (n < 2 || n > 6) { std::cerr << "--staged-max-calls must be 2..6\n"; return 2; }
            o.staged_max_calls = static_cast<std::uint32_t>(n);
        }
        else if (a == "--staged-deadline-ms") {
            std::string v; need(v);
            const long long n = std::atoll(v.c_str());
            if (n < 1000 || n > 900000) { std::cerr << "--staged-deadline-ms must be 1000..900000\n"; return 2; }
            o.staged_deadline_ms = static_cast<std::uint64_t>(n);
        }
        else if (a == "--help" || a == "-h") { usage(); return 0; }
        else { std::cerr << "unknown argument: " << a << "\n"; usage(); return 2; }
    }
#if defined(_WIN32)
    SetConsoleCtrlHandler(on_ctrl, TRUE);
    SetConsoleOutputCP(CP_UTF8);
#else
    std::signal(SIGINT, on_sigint);
    std::signal(SIGPIPE, SIG_IGN);       // a peer reset must surface as an I/O error, not kill the process
#endif
    Journal journal;
    if (!o.evidence.empty() && !journal.open(o.evidence, o.evidence_answers)) { std::cerr << "[Nanshe] cannot open evidence directory\n"; return 2; }

    salix::datapacket::SteadyClock clock;
    auto keys = nanshe::net::make_session_attestation(clock);
    if (!keys.valid()) { std::cerr << "[Nanshe] OS random source unavailable; refusing to start\n"; return 5; }
    salix::datapacket::NonceLedger ledger(clock, salix::datapacket::ReplayPolicy{});
    nanshe::net::OnlineGate gate;
    nanshe::net::LiveFetchSettings fs;
    fs.ca_file = o.ca_file;
    nanshe::net::LiveReadingFetcher fetcher(gate, *keys.signer, clock, fs);
    nanshe::cli::LiveReadingPort port(gate, fetcher);
    nanshe::research::ResearchSession session(port, *keys.verifier, ledger);
    auto select_provider = [&](const std::string& id, const std::string& lang) -> bool {
        if (id == "wikipedia") { session.set_provider(nanshe::research::make_wikipedia_provider(lang)); return true; }
        if (id == "brave") {
            std::string source;
            std::string key = nanshe::research::load_brave_api_key(source);
            session.set_provider(nanshe::research::make_brave_provider(key));
            for (char& c : key) c = '\0';
            std::cout << "[Nanshe] Brave token: " << (source.empty() ? "NOT configured" : "configured from " + source) << "\n";
            return true;
        }
        return false;
    };
    if (!select_provider(o.provider, o.lang)) { std::cerr << "unknown provider " << o.provider << "\n"; return 2; }
    if (o.online) gate.enable();

    std::string model_label = "none";
#if NANSHE_RESEARCH_WITH_MODEL
    std::unique_ptr<nanshe::engine::llama::GraniteConversationEngine> engine;
    nanshe::core::SteadyMonoClock mono;
    nanshe::core::ResourcePolicy rpolicy;
    rpolicy.thread_ceiling = o.thread_ceiling;
    rpolicy.approved_gpu_layers = o.gpu_layers;
    rpolicy.require_known_memory = o.require_known_memory;
    if (!o.model.empty()) {
        // Governor dry-run BEFORE any load: capacity is not permission.
        nanshe::core::ModelFootprint footprint;
        {
            std::ifstream f(o.model, std::ios::binary | std::ios::ate);
            if (f) footprint.file_bytes = static_cast<std::uint64_t>(f.tellg());
        }
        const auto cap = nanshe::core::sample_host(mono.now_ms());
        const auto admission = nanshe::core::admit_model_load(cap, rpolicy, footprint, mono.now_ms());
        std::cout << "[Nanshe] host: ram_available=" << (cap.ram_available ? std::to_string(*cap.ram_available >> 20) + " MiB" : std::string("unknown"))
                  << " ram_total=" << (cap.ram_total ? std::to_string(*cap.ram_total >> 20) + " MiB" : std::string("unknown"))
                  << " cpu_threads=" << (cap.cpu_threads ? std::to_string(*cap.cpu_threads) : std::string("unknown")) << " (" << cap.source << ")\n";
        std::cout << "[Nanshe] " << nanshe::core::describe_admission(admission) << "\n";
        journal.write("governor", "\"admit\":" + std::string(admission.admit ? "true" : "false") + ",\"threads\":" + std::to_string(admission.threads) +
                                  ",\"gpu_layers\":" + std::to_string(admission.gpu_layers) + ",\"diagnostic\":\"" +
                                  nanshe::core::diagnostic_name(admission.diagnostic) + "\"");
        if (!admission.admit) { std::cerr << "[Nanshe] model load refused by the resource governor: " << admission.reason << "\n"; return 4; }
        nanshe::engine::llama::GpuOffloadPolicy policy;
        policy.layers = admission.gpu_layers;   // never above the approved --gpu-layers
        if (!nanshe::engine::llama::valid_gpu_policy(policy)) { std::cerr << "[Nanshe] invalid --gpu-layers\n"; return 2; }
        const auto profile = o.profile == "qwen" ? nanshe::engine::llama::ConversationModelProfile::Qwen4
                                                 : nanshe::engine::llama::ConversationModelProfile::Granite33;
        engine = std::make_unique<nanshe::engine::llama::GraniteConversationEngine>(profile, policy);
        engine->set_thread_count(admission.threads);
        const auto t0 = now_ms();
        if (!engine->load_model_asset(o.model)) {
            std::cerr << "[Nanshe] model load FAILED for " << o.model << " (profile " << o.profile << ", gpu_layers=" << o.gpu_layers
                      << "); GPU layers are never silently moved to CPU. backend: " << engine->backend_diagnostics() << "\n";
            journal.write("model_load", "\"ok\":false,\"profile\":\"" + o.profile + "\"");
            return 4;
        }
        const auto slash = o.model.find_last_of("/\\");
        model_label = (slash == std::string::npos ? o.model : o.model.substr(slash + 1)) + " (" + o.profile + ", gpu_layers=" + std::to_string(o.gpu_layers) + ")";
        std::cout << "[Nanshe] model loaded in " << (now_ms() - t0) << " ms: " << model_label << "\n";
        std::cout << "[Nanshe] backend: " << engine->backend_diagnostics() << "\n";
        journal.write("model_load", "\"ok\":true,\"model\":\"" + json_escape(model_label) + "\",\"load_ms\":" + std::to_string(now_ms() - t0));
    }
    // The NSH1 inference worker owns the model from here on (the same worker the Windows pipe
    // and chat-tools use); this CLI only submits typed adaptive requests to it.
    std::unique_ptr<nanshe::core::InferenceWorker> worker;
    if (engine) worker = std::make_unique<nanshe::core::InferenceWorker>(std::move(engine), 1, 1024);
    // Cooperative memory-pressure probe for the governor, rate-limited to one host sample per 250 ms.
    std::uint64_t pressure_checked = 0;
    bool pressure_state = false;
    std::function<bool()> pressure = [&]() {
        const std::uint64_t now = mono.now_ms();
        if (now - pressure_checked < 250) return pressure_state;
        pressure_checked = now;
        pressure_state = nanshe::core::memory_pressure(nanshe::core::sample_host(now), rpolicy, now);
        return pressure_state;
    };
    auto infer = [&](const std::string& prompt, nanshe::core::TaskIntent intent, TurnReport& rep) -> bool {
        using nanshe::core::TurnOutcome;
        rep = TurnReport{};
        if (!worker) { rep.error = "no local model loaded (start with --model MODEL.gguf)"; return false; }
        nanshe::core::InferenceWorker::SubmitOptions opt;
        opt.adaptive = !o.legacy_budget;
        opt.intent = intent;                       // trusted: from the operator's text or /ask
        opt.client_max_body_bytes = o.max_answer_bytes;
        if (o.turn_deadline_ms) opt.client_deadline_ms = mono.now_ms() + o.turn_deadline_ms;
        opt.pressure = &pressure;
        const auto ticket = worker->submit(prompt, opt);
        if (ticket.status != nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted) {
            rep.error = "request refused at worker admission (busy or invalid)";
            return false;
        }
        // Ctrl+C becomes a cooperative cancel of the ACTIVE worker job.
        while (ticket.result.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
            if (g_cancel.load()) worker->cancel_active(ticket.id);
        const auto done = ticket.result.get();
        if (!done.has_typed) { rep.error = "worker returned no typed result"; return false; }
        rep.result = done.typed;
        rep.plan = rep.result.plan;
        const auto& r = rep.result;
        rep.answer = r.body;
        rep.ok = !r.body.empty() && (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial || r.outcome == TurnOutcome::Cancelled);
        if (!rep.ok) {
            static const char* names[] = {"none", "invalid-input", "model-unavailable", "format-rejected (model does not match the selected profile/template)",
                                          "context-limit", "backend-error", "empty-output", "unsafe-output", "output-too-large"};
            const auto i = static_cast<std::size_t>(r.failure);
            rep.error = std::string("no answer: outcome=") + nanshe::core::outcome_name(r.outcome) + " stop=" + nanshe::core::stop_reason_name(r.stop) +
                        " failure=" + (i < sizeof names / sizeof names[0] ? names[i] : "unknown");
            if (r.diagnostic != nanshe::core::DiagnosticCode::None) rep.error += std::string(" diagnostic=") + nanshe::core::diagnostic_name(r.diagnostic);
        }
        return rep.ok;
    };
    auto engine_loaded = [&]() { return worker != nullptr; };
#else
    if (!o.model.empty()) std::cout << "[Nanshe] this build has no local model engine (configure with -DNANSHE_ENABLE_LLAMA=ON); research-only mode\n";
    auto infer = [&](const std::string&, nanshe::core::TaskIntent, TurnReport& rep) -> bool {
        rep = TurnReport{};
        rep.error = "this build has no local model engine (configure with -DNANSHE_ENABLE_LLAMA=ON)"; return false;
    };
    auto engine_loaded = []() { return false; };
#endif
    // Printed after every model turn: the truthful outcome, plus a plain-language label when
    // the text shown is not a completed answer.
    auto report_status = [&](const TurnReport& rep) {
        using nanshe::core::TurnOutcome;
        if (o.show_plan && !rep.plan.empty()) std::cout << "[Nanshe] " << rep.plan << "\n";
        if (rep.result.outcome == TurnOutcome::Partial) std::cout << "[Nanshe] PARTIAL ANSWER: " << outcome_note(rep.result) << ".\n";
        else if (rep.result.outcome == TurnOutcome::Cancelled) std::cout << "[Nanshe] CANCELLED: partial text above is not a finished answer.\n";
        if (rep.result.history_excerpted) std::cout << "[Nanshe] note: the full answer is shown; future turns replay a bounded excerpt of it.\n";
        if (rep.result.context_pairs_omitted) std::cout << "[Nanshe] note: " << nanshe::core::context_note(rep.result) << ".\n";
        std::cout << "[Nanshe] status: " << nanshe::core::describe_result(rep.result) << "\n";
    };
    // ---- Staged multi-source reading (BICP first slice) -----------------------------------
    std::vector<LocalSource> local_sources;
    auto add_local = [&](const std::string& arg) -> bool {
        if (local_sources.size() >= kMaxStagedSources) { std::cout << "[Nanshe] at most " << kMaxStagedSources << " local files; /forget first\n"; return false; }
        LocalSource ls;
        const std::string why = admit_local_source(arg, o.source_root, ls);
        if (!why.empty()) { std::cout << "[Nanshe] cannot add " << arg << ": " << why << "\n"; return false; }
        for (const auto& x : local_sources) if (x.path == ls.path) { std::cout << "[Nanshe] already added: " << ls.label << "\n"; return false; }
        std::cout << "[Nanshe] added [" << (local_sources.size() + 1) << "] " << ls.label << " (" << nanshe::bicp::modality_name(ls.modality) << ", "
                  << ls.bytes.size() << " bytes, sha256 " << nanshe::bicp::hex(ls.digest, 16) << "...)\n";
        journal.write("source_add", "\"label\":\"" + json_escape(ls.label) + "\",\"modality\":\"" + nanshe::bicp::modality_name(ls.modality) +
                                    "\",\"bytes\":" + std::to_string(ls.bytes.size()) + ",\"sha256\":\"" + nanshe::bicp::hex(ls.digest) + "\"");
        local_sources.push_back(std::move(ls));
        return true;
    };
    for (const auto& src : o.sources) if (!add_local(src)) return 2;
    std::unique_ptr<nanshe::bicp::SourceSet> last_staged_set;   // for /show after a staged task
    std::string last_staged_answer;                              // for /request propose (untrusted)

    // ---- Offline VCCC research consignments --------------------------------------------
    namespace rc = nanshe::consignment;
    rc::RequestLedger request_ledger;
    std::optional<rc::ResearchRequest> draft;
    std::vector<rc::Proposal> proposals;
    std::vector<rc::IntakeResult> consigned;                     // admitted deliveries, read by /staged
    std::uint64_t request_seq = 0;
    // Owner decision N1 (B): with --evidence, the request ledger persists beside the issued
    // manifests, so one-admission-per-request and replay refusal hold across sessions.
    const bool ledger_persistent = journal.enabled();
    if (ledger_persistent) {
        std::string err;
        if (!rc::load_ledger(journal.dir(), request_ledger, err)) {
            std::cerr << "[Nanshe] request ledger refused (" << err << "); fix or move " << rc::kLedgerFileName << " in the evidence folder\n";
            return 2;
        }
        if (request_ledger.size())
            std::cout << "[Nanshe] request ledger: " << request_ledger.size() << " request(s) loaded from the evidence folder\n";
    }
    auto issue_manifest_file = [&](const std::string& arg) -> bool {
        std::string path;
        const std::string why = resolve_in_root(arg, o.source_root, false, path);
        if (!why.empty()) { std::cout << "[Nanshe] cannot read manifest " << arg << ": " << why << "\n"; return false; }
        std::string text;
        if (!read_bounded(path, rc::kMaxManifestTextBytes, text)) { std::cout << "[Nanshe] manifest " << arg << " is unreadable or larger than 64 KiB\n"; return false; }
        rc::ResearchRequest req;
        std::string err;
        if (!rc::parse_manifest(text, req, err)) { std::cout << "[Nanshe] manifest " << arg << " refused: " << err << "\n"; return false; }
        const auto d = rc::manifest_digest(req);
        if (request_ledger.find(d)) return true;
        if (ledger_persistent && !rc::record_issue(journal.dir(), req, err)) { std::cout << "[Nanshe] manifest " << arg << " not recorded: " << err << "\n"; return false; }
        if (!request_ledger.issue(req, err)) { std::cout << "[Nanshe] manifest " << arg << " refused: " << err << "\n"; return false; }
        std::cout << "[Nanshe] request bound from " << nanshe::bicp::sanitize_label(arg) << ": manifest " << req.manifest_id << " correlation " << req.correlation
                  << " sha256 " << rc::to_hex(d) << "\n";
        journal.write("request_bound", "\"manifest\":" + std::to_string(req.manifest_id) + ",\"correlation\":" + std::to_string(req.correlation) +
                                       ",\"manifest_sha256\":\"" + rc::to_hex(d) + "\"");
        return true;
    };
    auto import_consignment = [&](const std::string& folder_arg) -> bool {
        std::string folder;
        const std::string why = resolve_in_root(folder_arg, o.source_root, true, folder);
        if (!why.empty()) { std::cout << "[Nanshe] cannot import " << folder_arg << ": " << why << "\n"; return false; }
        const std::string label = std::filesystem::path(folder).filename().string();
        rc::FolderConsignmentSource src(folder, label);
        g_cancel.store(false);
        const nanshe::core::SteadyMonoClock intake_clock;
        const auto r = rc::intake(src, request_ledger, intake_clock, g_cancel);
        std::cout << "[Nanshe] consignment " << label << ": " << rc::outcome_name(r.outcome);
        if (r.error != rc::IntakeError::None) std::cout << " (" << rc::intake_error_name(r.error) << ")";
        std::cout << " - " << r.detail << "\n";
        if (r.retries) std::cout << "[Nanshe]   transient read retries: " << r.retries << "\n";
        for (const auto& a : r.admitted)
            std::cout << "[Nanshe]   admitted item " << a.id << " " << a.source << " (" << a.mime << ", " << a.payload.size() << " bytes, sha256 "
                      << rc::to_hex(a.sha256).substr(0, 16) << "...)\n";
        for (const auto& n : r.not_admitted)
            std::cout << "[Nanshe]   not admitted item " << n.id << " " << n.source << ": " << n.state << " " << n.reason
                      << (n.detail.empty() ? "" : " - " + n.detail) << "\n";
        if (r.outcome == rc::IntakeOutcome::Admitted || r.outcome == rc::IntakeOutcome::Partial)
            std::cout << "[Nanshe]   approved by " << r.report.approver << "; inspector: " << r.report.inspector
                      << "\n[Nanshe]   items are passive data for /staged; nothing in them is followed or run.\n";
        std::cout << "[Nanshe] receipt:\n" << r.receipt;
        std::string fields = "\"label\":\"" + json_escape(label) + "\",\"outcome\":\"" + rc::outcome_name(r.outcome) + "\",\"error\":\"" +
                             rc::intake_error_name(r.error) + "\",\"manifest\":" + std::to_string(r.manifest_id) + ",\"correlation\":" +
                             std::to_string(r.correlation) + ",\"admitted\":" + std::to_string(r.admitted.size()) + ",\"not_admitted\":" +
                             std::to_string(r.not_admitted.size()) + ",\"retries\":" + std::to_string(r.retries) + ",\"receipt\":\"" + json_escape(r.receipt) + "\"";
        journal.write("consignment_import", fields);
        const bool fresh = r.outcome == rc::IntakeOutcome::Admitted || r.outcome == rc::IntakeOutcome::Partial;
        if (fresh && ledger_persistent) {
            std::string err;
            if (!rc::record_admission(journal.dir(), r.manifest_sha256, r.fingerprint, err))
                std::cout << "[Nanshe] WARNING: admission not saved to the request ledger (" << err << "); a later session may admit it again\n";
        }
        bool loaded = false;
        for (const auto& c : consigned) loaded = loaded || c.fingerprint == r.fingerprint;
        if ((fresh || r.outcome == rc::IntakeOutcome::AlreadyAdmitted) && !r.admitted.empty() && !loaded) {
            consigned.push_back(r);
            if (r.outcome == rc::IntakeOutcome::AlreadyAdmitted) std::cout << "[Nanshe]   verified items loaded again for reading in this session\n";
        }
        return fresh || r.outcome == rc::IntakeOutcome::AlreadyAdmitted;
    };
    for (const auto& m : o.manifests) if (!issue_manifest_file(m)) return 2;
    for (const auto& c : o.consignments) if (!import_consignment(c)) return 2;
    // Runs one staged task; returns 0 completed, 1 partial, 3 cancelled/failed/refused.
    auto run_staged = [&](const std::string& question) -> int {
#if NANSHE_RESEARCH_WITH_MODEL
        if (!worker) { std::cout << "[Nanshe] no local model loaded (start with --model MODEL.gguf)\n"; return 3; }
        nanshe::bicp::SourceSet set;
        std::vector<std::string> paths;                     // local path per SourceId, "" = research
        for (const auto& ls : local_sources) {
            const auto e = set.admit(ls.modality, ls.label, "local file", ls.bytes);
            if (e != nanshe::bicp::Error::None) { std::cout << "[Nanshe] skipped " << ls.label << ": " << nanshe::bicp::error_name(e) << "\n"; continue; }
            paths.push_back(ls.path);
        }
        for (const auto& rs : session.sources()) {
            // Already admitted through the DataPacket reading lane: derived page text, cited by
            // its own line ranges plus URL and retrieval digest. Never re-fetched here. The
            // snapshot is the length-preserving model-safe form of that text (control-token
            // prefixes and control bytes neutralised), so its line ranges match the page text.
            std::string text = nanshe::research::sanitize_for_model(rs.text);
            if (text.size() > kLocalSourceLimit) {
                text.resize(nanshe::core::utf8_floor(text, static_cast<std::size_t>(kLocalSourceLimit)));
                std::cout << "[Nanshe] note: fetched source [" << rs.number << "] is read from its first 128 KiB only\n";
            }
            const auto e = set.admit(nanshe::bicp::Modality::PassiveResearchText, rs.title.empty() ? rs.host : rs.title,
                                     rs.final_url + " (fetched " + rs.fetched_utc + ", sha256 " + rs.digest_hex.substr(0, 16) + "...)", std::move(text));
            if (e != nanshe::bicp::Error::None) { std::cout << "[Nanshe] skipped fetched source [" << rs.number << "]: " << nanshe::bicp::error_name(e) << "\n"; continue; }
            paths.emplace_back();
        }
        for (const auto& c : consigned) {
            if (!c.not_admitted.empty())
                std::cout << "[Nanshe] note: consignment " << c.manifest_id << " was partial: " << c.not_admitted.size()
                          << " requested item(s) were not admitted by VCCC and are not part of this answer\n";
            const std::size_t before = set.size();
            for (const auto& note : rc::admit_to_sources(c, set)) std::cout << "[Nanshe] consignment " << c.manifest_id << ": " << note << "\n";
            for (std::size_t k = before; k < set.size(); ++k) paths.emplace_back();   // immutable, verified snapshots
        }
        if (set.size() == 0) { std::cout << "[Nanshe] nothing to read: /add a local file, /open a search result or /consignment import first\n"; return 3; }
        nanshe::bicp::TaskBudget budget;
        budget.max_calls = o.staged_max_calls;
        budget.deadline_ms = o.staged_deadline_ms;
        budget.max_answer_bytes = std::min<std::uint64_t>(o.max_answer_bytes, 65536);
        nanshe::bicp::WorkerStageRunner runner(*worker, &pressure);
        nanshe::bicp::Pipeline pipeline(set, runner, mono, budget);
        nanshe::bicp::TaskHooks hooks;
        hooks.still_current = [&](const nanshe::bicp::SourceSnapshot& snap) {
            const std::string& path = paths[snap.id - 1];
            if (path.empty()) return true;                  // immutable research snapshot
            std::string now;
            return read_bounded(path, kLocalSourceLimit, now) && nanshe::bicp::sha256(now) == snap.digest;
        };
        hooks.pressure = [&]() { return pressure(); };
        std::uint64_t stage_t0 = now_ms();
        hooks.plan = [&](const std::string& line) { std::cout << "[Nanshe] staged plan: " << line << "\n"; stage_t0 = now_ms(); };
        hooks.stage_done = [&](const nanshe::bicp::StageReport& rep) {
            const auto& r = rep.result;
            std::cout << "[Nanshe] stage " << rep.id << " " << nanshe::bicp::phase_name(rep.phase) << " " << rep.target << ": outcome="
                      << nanshe::core::outcome_name(r.outcome) << " stop=" << nanshe::core::stop_reason_name(r.stop) << " prompt_tokens="
                      << r.counters.prompt_tokens << " sampled=" << r.counters.sampled;
            if (rep.phase != nanshe::bicp::Phase::Synthesize) std::cout << " notes=" << rep.accepted << " refused_lines=" << rep.rejected;
            if (rep.store_error != nanshe::bicp::Error::None) std::cout << " rejected=" << nanshe::bicp::error_name(rep.store_error);
            std::cout << " (" << (now_ms() - stage_t0) << " ms)\n";
            if (o.show_plan && !r.plan.empty()) std::cout << "[Nanshe]   " << r.plan << "\n";
            stage_t0 = now_ms();
        };
        g_cancel.store(false);
        const auto r = pipeline.run({question, model_label}, g_cancel, hooks);
        using nanshe::core::TurnOutcome;
        if (r.outcome == TurnOutcome::Refused) std::cout << "[Nanshe] staged task refused: " << nanshe::bicp::error_name(r.error) << "\n";
        else if (!r.answer.empty()) {
            std::cout << (r.evidence_table ? "[Nanshe] staged result (deterministic evidence table, not a model answer):\n"
                                           : "[Nanshe] staged answer (local model, " + std::to_string(r.used.calls) + " separate calls; NOT fact-verified):\n")
                      << r.answer << "\n";
        }
        if (r.outcome == TurnOutcome::Partial)
            std::cout << "[Nanshe] PARTIAL ANSWER: not every selected segment was read completely, or the final call stopped early; see coverage below.\n";
        else if (r.outcome == TurnOutcome::Cancelled)
            std::cout << "[Nanshe] CANCELLED: the text above is not a finished answer.\n";
        else if (r.outcome == TurnOutcome::Failed)
            std::cout << "[Nanshe] staged task FAILED: " << nanshe::bicp::error_name(r.error) << " (no checked evidence to answer from)\n";
        for (const auto& q : r.qualifications) std::cout << "[Nanshe] note: " << q << "\n";
        if (!r.unverified_citations.empty()) {
            std::cout << "[Nanshe] WARNING: citation label(s) in the answer do not match any span read in this task:";
            for (const auto& c : r.unverified_citations) std::cout << " [" << c << "]";
            std::cout << "\n";
        }
        std::cout << "Sources:\n";
        for (const auto& sp : set.all()) {
            std::string read, missing;
            for (const auto& u : r.units) {
                if (u.unit.source != sp->id) continue;
                const std::string label = nanshe::bicp::span_label(set, u.unit.core).substr(std::to_string(sp->id).size() + 2);
                if (u.state == nanshe::bicp::UnitState::Read) read += (read.empty() ? "" : ", ") + label;
                else missing += (missing.empty() ? "" : ", ") + label + " (" + (u.note.empty() ? nanshe::bicp::unit_state_name(u.state) : u.note) + ")";
            }
            std::cout << "  [S" << sp->id << "] " << sp->label << " (" << nanshe::bicp::modality_name(sp->modality) << ", " << sp->line_count()
                      << " lines, sha256 " << nanshe::bicp::hex(sp->digest, 16) << "...) " << sp->origin << "\n      read: " << (read.empty() ? "nothing" : read) << "\n";
            if (!missing.empty()) std::cout << "      not fully read: " << missing << "\n";
        }
        std::cout << "[Nanshe] staged status: " << nanshe::bicp::describe_task(r) << "\n";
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
        if (journal.answers()) fields += ",\"question\":\"" + json_escape(question) + "\",\"answer\":\"" + json_escape(r.answer) + "\"";
        journal.write("staged", fields);
        // One logical exchange enters the conversation (never stage text, never an evidence
        // table), so ordinary follow-up turns can refer to it. Same worker FIFO, no inference.
        if (!r.evidence_table && !r.answer.empty() && (r.outcome == TurnOutcome::Completed || r.outcome == TurnOutcome::Partial)) {
            std::string user = "(staged reading of";
            for (const auto& sp : set.all()) user += " S" + std::to_string(sp->id) + " " + sp->label + ";";
            user += ") " + question;
            user.resize(nanshe::core::utf8_floor(user, 1024));
            const auto t = worker->submit_record(user, r.answer, r.outcome != TurnOutcome::Completed);
            const bool stored = t.status == nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted &&
                                t.result.get().code == nanshe::core::InferenceWorker::ResultCode::Completed;
            std::cout << (stored ? "[Nanshe] conversation: this question and a bounded excerpt of the answer were added as one exchange; ask follow-ups normally.\n"
                                 : "[Nanshe] conversation: the staged answer could not be added to the conversation (history limits); follow-ups will not see it.\n");
        }
        last_staged_set = std::make_unique<nanshe::bicp::SourceSet>(std::move(set));
        last_staged_answer = r.evidence_table ? std::string() : r.answer;
        return r.outcome == TurnOutcome::Completed ? 0 : r.outcome == TurnOutcome::Partial ? 1 : 3;
#else
        (void)question;
        std::cout << "[Nanshe] this build has no local model engine (configure with -DNANSHE_ENABLE_LLAMA=ON)\n";
        return 3;
#endif
    };
    journal.write("start", "\"model\":\"" + json_escape(model_label) + "\",\"online\":" + (gate.online() ? "true" : "false") +
                  ",\"provider\":\"" + json_escape(session.provider()->id()) + "\"");
    if (!o.staged_ask.empty()) {
        const int rc = run_staged(o.staged_ask);
#if NANSHE_RESEARCH_WITH_MODEL
        if (worker) worker->stop_and_join(nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending);
#endif
        journal.write("exit", "");
        return rc;
    }
    std::cout << "[Nanshe] research CLI ready. Mode: " << (gate.online() ? "ONLINE" : "OFFLINE") << ". Type /help.\n";

    std::string line;
    while (true) {
        std::cout << (gate.online() ? "nanshe[online]> " : "nanshe[offline]> ") << std::flush;
        if (!std::getline(std::cin, line)) break;
        line = trim(line);
        if (line.empty()) continue;
        g_cancel.store(false);
        if (line == "/exit" || line == "/quit") break;
        if (line == "/help") { help(); continue; }
        if (line == "/status") {
            std::string why;
            const bool conf = session.provider()->configured(why);
            std::cout << "[Nanshe] mode=" << (gate.online() ? "ONLINE" : "OFFLINE") << " provider=" << session.provider()->display_name()
                      << " (" << (conf ? "ready" : "NOT configured: " + why) << ") model=" << model_label
                      << " budget=" << (o.legacy_budget ? "legacy-128" : "adaptive") << " max_answer_bytes=" << o.max_answer_bytes
                      << " sources=" << session.sources().size() << "\n";
            continue;
        }
        if (line == "/online on") { gate.enable(); journal.write("online", "\"on\":true"); std::cout << "[Nanshe] ONLINE: HTTPS retrieval allowed for explicit /search, /open and /read only.\n"; continue; }
        if (line == "/online off") { gate.disable(); journal.write("online", "\"on\":false"); std::cout << "[Nanshe] OFFLINE: no DNS or network activity.\n"; continue; }
        if (line.rfind("/provider ", 0) == 0) {
            std::istringstream ss(line.substr(10));
            std::string id, lang = "en";
            ss >> id >> lang;
            if (!select_provider(id, lang)) std::cout << "[Nanshe] unknown provider (wikipedia, brave)\n";
            else std::cout << "[Nanshe] provider: " << session.provider()->display_name() << "\n";
            continue;
        }
        if (line.rfind("/search ", 0) == 0) {
            const std::string q = trim(line.substr(8));
            const auto t0 = now_ms();
            const auto r = session.search(q, 5, g_cancel);
            const auto ms = now_ms() - t0;
            const std::vector<std::uint8_t> qb(q.begin(), q.end());
            std::string fields = "\"provider\":\"" + json_escape(r.provider) + "\",\"query_sha256\":\"" + sha_hex(qb) + "\",\"query_bytes\":" + std::to_string(q.size()) +
                                 (journal.answers() ? ",\"query\":\"" + json_escape(q) + "\"" : std::string()) + ",\"category\":\"" + json_escape(r.category) +
                                 "\",\"detail\":\"" + json_escape(r.detail) + "\",\"results\":" + std::to_string(r.results.size()) + ",\"elapsed_ms\":" + std::to_string(ms);
            for (const auto& t : r.tls_lines) fields += ",\"hop\":\"" + json_escape(t) + "\"";
            if (!session.journal().empty()) fields += ",\"dpr1_sha256\":\"" + sha_hex(session.journal().back().dpr1) + "\"";
            journal.write("search", fields);
            if (!r.ok) { std::cout << "[Nanshe] search FAILED: " << r.category << (r.detail.empty() ? "" : " - " + r.detail) << "\n"; for (const auto& t : r.tls_lines) std::cout << "    hop: " << t << "\n"; continue; }
            std::cout << "[Nanshe] " << r.results.size() << " result(s) from " << r.provider << " in " << ms << " ms (untrusted data):\n";
            for (std::size_t i = 0; i < r.results.size(); ++i)
                std::cout << "  " << (i + 1) << ". " << r.results[i].title << "\n     " << r.results[i].url << (r.results[i].fetchable ? "" : "  [not fetchable under URL policy]")
                          << "\n     " << nanshe::research::utf8_prefix(r.results[i].snippet, 200) << "\n";
            for (const auto& t : r.tls_lines) std::cout << "    hop: " << t << "\n";
            if (!r.results.empty()) std::cout << "[Nanshe] use /open N to fetch selected results.\n";
            continue;
        }
        if (line == "/results") {
            const auto& rs = session.last_results();
            if (rs.empty()) std::cout << "[Nanshe] no results yet\n";
            for (std::size_t i = 0; i < rs.size(); ++i) std::cout << "  " << (i + 1) << ". " << rs[i].title << " - " << rs[i].url << "\n";
            continue;
        }
        if (line.rfind("/open ", 0) == 0 || line.rfind("/read ", 0) == 0) {
            std::vector<std::string> urls, titles;
            if (line.rfind("/open ", 0) == 0) {
                const auto nums = parse_numbers(line.substr(6));
                const auto& rs = session.last_results();
                if (nums.empty() || nums.size() > 3) { std::cout << "[Nanshe] usage: /open N[,N,N] (at most 3)\n"; continue; }
                bool bad = false;
                for (const auto n : nums) { if (n == 0 || n > rs.size()) { bad = true; break; } urls.push_back(rs[n - 1].url); titles.push_back(rs[n - 1].title); }
                if (bad) { std::cout << "[Nanshe] no such result number\n"; continue; }
            } else {
                urls.push_back(trim(line.substr(6)));
                titles.push_back("");
            }
            const auto t0 = now_ms();
            const auto r = session.read(urls, titles, g_cancel);
            const auto ms = now_ms() - t0;
            std::string fields = "\"elapsed_ms\":" + std::to_string(ms) + ",\"added\":" + std::to_string(r.added.size());
            for (const auto& u : urls) fields += ",\"url\":\"" + json_escape(u) + "\"";
            for (const auto& f : r.failures) fields += ",\"failure\":\"" + json_escape(f) + "\"";
            for (const auto n : r.added) for (const auto& s : session.sources()) if (s.number == n) {
                fields += ",\"source\":{\"n\":" + std::to_string(n) + ",\"final_url\":\"" + json_escape(s.final_url) + "\",\"sha256\":\"" + s.digest_hex +
                          "\",\"bytes\":" + std::to_string(s.bytes) + ",\"mime\":\"" + s.mime + "\",\"text_bytes\":" + std::to_string(s.text.size()) + "}";
                for (const auto& t : s.tls_lines) fields += ",\"hop\":\"" + json_escape(t) + "\"";
            }
            if (!session.journal().empty()) fields += ",\"dpr1_sha256\":\"" + sha_hex(session.journal().back().dpr1) + "\"";
            journal.write("read", fields);
            for (const auto& f : r.failures) std::cout << "[Nanshe] read FAILED: " << f << "\n";
            for (const auto n : r.added) for (const auto& s : session.sources()) if (s.number == n) {
                std::cout << "[Nanshe] source [" << n << "] " << s.title << "\n    " << s.final_url << "\n    " << s.bytes << " bytes " << s.mime
                          << " sha256=" << s.digest_hex.substr(0, 16) << "... fetched " << s.fetched_utc << (s.truncated ? " (text truncated)" : "") << "\n";
                for (const auto& t : s.tls_lines) std::cout << "    hop: " << t << "\n";
                if (s.injection_warning) std::cout << "    WARNING: this page contains instruction-like text; it is treated as data only.\n";
            }
            std::cout << "[Nanshe] read finished in " << ms << " ms\n";
            continue;
        }
        if (line == "/sources") {
            if (session.sources().empty()) std::cout << "[Nanshe] no sources fetched\n";
            for (const auto& s : session.sources())
                std::cout << "  [" << s.number << "] " << s.title << " - " << s.final_url << " (" << s.bytes << " bytes, sha256 " << s.digest_hex.substr(0, 16) << "..., " << s.fetched_utc << ")\n";
            continue;
        }
        if (line.rfind("/source ", 0) == 0) {
            const auto nums = parse_numbers(line.substr(8));
            bool shown = false;
            if (nums.size() == 1) for (const auto& s : session.sources()) if (s.number == nums[0]) {
                shown = true;
                std::cout << "  [" << s.number << "] " << s.title << "\n  requested " << s.requested_url << "\n  final     " << s.final_url << "\n";
                for (const auto& c : s.redirect_chain) std::cout << "  redirect  " << c << "\n";
                for (const auto& t : s.tls_lines) std::cout << "  hop       " << t << "\n";
                std::cout << "  sha256 " << s.digest_hex << "\n  --- untrusted text (first 600 bytes) ---\n" << nanshe::research::utf8_prefix(s.text, 600) << "\n  ---\n";
            }
            if (!shown) std::cout << "[Nanshe] no such source\n";
            continue;
        }
        if (line == "/clear") { session.clear_sources(); std::cout << "[Nanshe] sources cleared\n"; continue; }
        if (line.rfind("/add ", 0) == 0) { add_local(trim(line.substr(5))); continue; }
        if (line == "/files") {
            if (local_sources.empty()) std::cout << "[Nanshe] no local files admitted (/add PATH)\n";
            for (std::size_t i = 0; i < local_sources.size(); ++i)
                std::cout << "  [" << (i + 1) << "] " << local_sources[i].label << " (" << nanshe::bicp::modality_name(local_sources[i].modality) << ", "
                          << local_sources[i].bytes.size() << " bytes, sha256 " << nanshe::bicp::hex(local_sources[i].digest, 16) << "...)\n";
            continue;
        }
        if (line == "/forget") { local_sources.clear(); std::cout << "[Nanshe] local files forgotten\n"; continue; }
        if (line.rfind("/request", 0) == 0) {
            std::istringstream in(line.substr(8));
            std::string sub;
            in >> sub;
            if (sub == "new") {
                std::string purpose;
                std::getline(in, purpose);
                purpose = trim(purpose);
                const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
                rc::ResearchRequest d;
                d.manifest_id = now / 1000 * 10 + (++request_seq % 10);
                d.correlation = now * 10 + (request_seq % 10);
                d.purpose = purpose;
                draft = d;
                std::cout << "[Nanshe] request draft: manifest " << d.manifest_id << " correlation " << d.correlation << "; /request add ITEMS, then /request issue\n";
            } else if (sub == "add" || sub == "accept") {
                if (!draft) { std::cout << "[Nanshe] no draft: /request new PURPOSE first\n"; continue; }
                rc::RequestItem item;
                item.id = draft->items.empty() ? 1 : draft->items.back().id + 1;
                item.max_bytes = 256 * 1024;
                if (sub == "accept") {
                    std::size_t n = 0;
                    in >> n;
                    if (n == 0 || n > proposals.size()) { std::cout << "[Nanshe] usage: /request accept N (see /request propose)\n"; continue; }
                    item.https = proposals[n - 1].https;
                    item.reference = proposals[n - 1].reference;
                    item.mime = proposals[n - 1].mime;
                } else {
                    std::string kind, more;
                    in >> kind >> item.reference >> item.mime;
                    item.https = kind == "https";
                    if (kind != "local" && kind != "https") { std::cout << "[Nanshe] usage: /request add local|https REF MIME [MAX_BYTES] [sha256=HEX]\n"; continue; }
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
                if (!rc::validate_request(next, err) && err.rfind("purpose", 0) != 0) { std::cout << "[Nanshe] item refused: " << err << "\n"; continue; }
                draft = next;
                std::cout << "[Nanshe] draft item " << item.id << ": " << item.source_key() << " " << item.mime << " max " << item.max_bytes << " bytes"
                          << (item.https ? " (https: VCCC M01 records it but never fetches it)" : "") << "\n";
            } else if (sub == "propose") {
                proposals = rc::parse_need_proposals(last_staged_answer);
                if (proposals.empty()) std::cout << "[Nanshe] no NEED proposals in the last staged answer\n";
                for (std::size_t i = 0; i < proposals.size(); ++i)
                    std::cout << "  [" << (i + 1) << "] " << (proposals[i].https ? "https " : "local ") << proposals[i].reference << " " << proposals[i].mime
                              << "  (untrusted model proposal; /request accept " << (i + 1) << " to add it)\n";
            } else if (sub == "show" || sub == "issue") {
                if (!draft) { std::cout << "[Nanshe] no draft: /request new PURPOSE first\n"; continue; }
                std::string err;
                if (!rc::validate_request(*draft, err)) { std::cout << "[Nanshe] draft is not valid yet: " << err << "\n"; continue; }
                const std::string text = rc::canonical_manifest(*draft);
                const std::string hex = rc::to_hex(rc::manifest_digest(*draft));
                std::cout << text << "[Nanshe] manifest-sha256 " << hex << "\n";
                if (sub == "issue") {
                    if (request_ledger.find(rc::manifest_digest(*draft))) { std::cout << "[Nanshe] cannot issue: this exact manifest was already issued\n"; continue; }
                    std::string saved;
                    if (ledger_persistent) {
                        if (!rc::record_issue(journal.dir(), *draft, err)) { std::cout << "[Nanshe] cannot issue: " << err << "\n"; continue; }
                        saved = journal.dir() + "/" + rc::manifest_file_name(*draft);
                    }
                    if (!request_ledger.issue(*draft, err)) { std::cout << "[Nanshe] cannot issue: " << err << "\n"; continue; }
                    std::cout << "[Nanshe] issued. Nanshe never approves its own request: a VCCC operator must review it and approve exactly\n"
                              << "[Nanshe] this digest, e.g. vccc_consign run <manifest> --approve " << hex << " --approver <name> ...\n";
                    if (!saved.empty()) std::cout << "[Nanshe] manifest and request ledger entry written to the evidence folder: " << saved << "\n";
                    else std::cout << "[Nanshe] note: no --evidence folder, so this request is remembered for this session only\n";
                    journal.write("request_issue", "\"manifest\":" + std::to_string(draft->manifest_id) + ",\"correlation\":" +
                                                   std::to_string(draft->correlation) + ",\"manifest_sha256\":\"" + hex + "\",\"items\":" +
                                                   std::to_string(draft->items.size()));
                    draft.reset();
                }
            } else if (sub == "list") {
                if (request_ledger.size() == 0) std::cout << "[Nanshe] no issued requests\n";
                for (const auto& d : request_ledger.digests()) {
                    const auto* q = request_ledger.find(d);
                    const auto st = request_ledger.state(d);
                    std::cout << "  manifest " << q->manifest_id << " correlation " << q->correlation << " items " << q->items.size() << " "
                              << (st == rc::RequestState::Admitted ? "admitted" : st == rc::RequestState::Refused ? "refused" : "issued, awaiting VCCC delivery")
                              << " sha256 " << rc::to_hex(d).substr(0, 16) << "...\n";
                }
            } else {
                std::cout << "[Nanshe] usage: /request new|add|propose|accept|show|issue|list\n";
            }
            continue;
        }
        if (line.rfind("/consignment import ", 0) == 0) {
            std::istringstream in(line.substr(20));
            std::string folder, manifest;
            in >> folder >> manifest;
            if (!manifest.empty() && !issue_manifest_file(manifest)) continue;
            import_consignment(folder);
            continue;
        }
        if (line == "/consignments") {
            if (consigned.empty()) std::cout << "[Nanshe] no admitted consignments\n";
            for (const auto& c : consigned) {
                std::cout << "  consignment " << c.manifest_id << "/" << c.correlation << " " << rc::outcome_name(c.outcome) << ", approved by "
                          << c.report.approver << ":\n";
                for (const auto& a : c.admitted) std::cout << "    item " << a.id << " " << a.source << " (" << a.mime << ", " << a.payload.size() << " bytes)\n";
            }
            continue;
        }
        if (line == "/consignment forget") { consigned.clear(); std::cout << "[Nanshe] consignment items will no longer be read (admission records are kept)\n"; continue; }
        if (line.rfind("/show ", 0) == 0) {
            // Exact lines from the last staged task's snapshots, to check a citation such as [S2 L4-L9].
            std::string ref = trim(line.substr(6));
            if (!ref.empty() && ref.front() == '[') ref.erase(0, 1);
            if (!ref.empty() && ref.back() == ']') ref.pop_back();
            unsigned src = 0, a = 0, b = 0;
            const int got = std::sscanf(ref.c_str(), "S%u L%u-L%u", &src, &a, &b);
            if (got == 2) b = a;
            if (!last_staged_set) { std::cout << "[Nanshe] no staged task yet (/staged QUESTION)\n"; continue; }
            const auto* snap = last_staged_set->find(src);
            if (got < 2 || !snap || a == 0 || b < a || b > snap->line_count() || b - a > 200) {
                std::cout << "[Nanshe] usage: /show S<n> L<a>[-L<b>] (at most 200 lines, from the last staged task)\n";
                continue;
            }
            std::cout << "[S" << src << "] " << snap->label << " (sha256 " << nanshe::bicp::hex(snap->digest, 16) << "..., exact admitted bytes):\n"
                      << nanshe::bicp::render_lines(*snap, last_staged_set->lines(src, a, b), "  ");
            continue;
        }
        if (line.rfind("/staged ", 0) == 0 || line.rfind("/bicp ", 0) == 0) {
            run_staged(trim(line.substr(line.find(' ') + 1)));
            continue;
        }
        if (line.rfind("/ask ", 0) == 0) {
            const std::string q = trim(line.substr(5));
            std::vector<nanshe::research::PromptSource> ps;
            for (const auto& s : session.sources()) ps.push_back({s.number, s.title, s.host, s.text});
            const auto g = nanshe::research::build_grounded_prompt(q, ps);
            if (!g.ok) { std::cout << "[Nanshe] cannot ask: " << g.why << "\n"; continue; }
            TurnReport rep;
            const auto t0 = now_ms();
            g_cancel.store(false);
            const bool ok = infer(g.text, nanshe::core::TaskIntent::Research, rep);
            const auto ms = now_ms() - t0;
            const std::string& answer = rep.answer;
            const std::string& error = rep.error;
            std::string used;
            for (const auto n : g.used) used += (used.empty() ? "" : ",") + std::to_string(n);
            const std::vector<std::uint8_t> qb(q.begin(), q.end());
            std::string fields = "\"question_sha256\":\"" + sha_hex(qb) + "\",\"prompt_bytes\":" + std::to_string(g.text.size()) + ",\"sources\":[" + used + "],\"ok\":" +
                                 (ok ? "true" : "false") + ",\"latency_ms\":" + std::to_string(ms) + ",\"answer_bytes\":" + std::to_string(answer.size());
            if (!ok) fields += ",\"error\":\"" + json_escape(error) + "\"";
            fields += typed_json(rep.result);
            if (journal.answers()) fields += ",\"question\":\"" + json_escape(q) + "\",\"answer\":\"" + json_escape(answer) + "\"";
            journal.write("ask", fields);
            if (!ok) { std::cout << "[Nanshe] " << error << "\n"; if (engine_loaded()) report_status(rep); continue; }
            std::cout << "[Nanshe] grounded answer (local model, " << ms << " ms; NOT fact-verified):\n" << answer << "\n";
            report_status(rep);
            std::size_t fetched_bytes = 0;
            for (const auto& s : session.sources()) fetched_bytes += s.text.size();
            if (fetched_bytes > 2 * g.text.size())
                std::cout << "[Nanshe] tip: only short excerpts of " << fetched_bytes << " fetched bytes fit this single call; "
                          << "/staged " << q << " reads them in separate cited calls.\n";
            std::cout << "Sources given to the model:\n";
            for (const auto n : g.used) for (const auto& s : session.sources()) if (s.number == n)
                std::cout << "  [" << n << "] " << s.title << " - " << s.final_url << " (fetched " << s.fetched_utc << ", sha256 " << s.digest_hex.substr(0, 16) << "...)\n";
            continue;
        }
        if (line[0] == '/') { std::cout << "[Nanshe] unknown command; /help\n"; continue; }
        // ordinary local conversation (offline-capable)
        TurnReport rep;
        const auto t0 = now_ms();
        const bool ok = infer(line, nanshe::core::classify_intent(line), rep);
        const auto ms = now_ms() - t0;
        const std::string& answer = rep.answer;
        const std::string& error = rep.error;
        std::string fields = "\"ok\":" + std::string(ok ? "true" : "false") + ",\"prompt_bytes\":" + std::to_string(line.size()) + ",\"latency_ms\":" + std::to_string(ms) +
                             ",\"answer_bytes\":" + std::to_string(answer.size()) + ",\"online\":" + (gate.online() ? "true" : "false");
        if (!ok) fields += ",\"error\":\"" + json_escape(error) + "\"";
        fields += typed_json(rep.result);
        if (journal.answers()) fields += ",\"prompt\":\"" + json_escape(line) + "\",\"answer\":\"" + json_escape(answer) + "\"";
        journal.write("chat", fields);
        if (!ok) { std::cout << "[Nanshe] " << error << "\n"; if (engine_loaded()) report_status(rep); continue; }
        std::cout << "[Nanshe] (" << ms << " ms, local model, offline knowledge only) " << answer << "\n";
        report_status(rep);
    }
#if NANSHE_RESEARCH_WITH_MODEL
    if (worker) worker->stop_and_join(nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending);
#endif
    journal.write("exit", "");
    std::cout << "[Nanshe] bye\n";
    return 0;
}
