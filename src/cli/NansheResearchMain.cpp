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
#include <datapacket/MonotonicClock.h>
#include <datapacket/Sha256.h>
#if NANSHE_RESEARCH_WITH_MODEL
#include <core/InferenceFailure.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#endif
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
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
        const std::string name = dir + "/nanshe-research-" + std::to_string(std::time(nullptr)) + ".jsonl";
        out_.open(name, std::ios::out | std::ios::app | std::ios::binary);
        path_ = name;
        return static_cast<bool>(out_);
    }
    bool enabled() const { return static_cast<bool>(out_); }
    bool answers() const { return answers_; }
    const std::string& path() const { return path_; }
    void write(const std::string& kind, const std::string& fields) {
        if (!out_) return;
        out_ << "{\"utc\":\"" << nanshe::research::utc_iso8601(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count())) << "\",\"event\":\"" << kind << "\"" << (fields.empty() ? "" : ",") << fields << "}\n";
        out_.flush();
    }
private:
    std::ofstream out_;
    std::string path_;
    bool answers_ = false;
};

struct Options {
    std::string model, profile = "granite", provider = "wikipedia", lang = "en", evidence, ca_file;
    int gpu_layers = 0;
    bool online = false, evidence_answers = false;
};
void usage() {
    std::cout <<
        "usage: nanshe-research [--model MODEL.gguf] [--profile granite|qwen] [--gpu-layers N]\n"
        "                       [--provider wikipedia|brave] [--lang en] [--online]\n"
        "                       [--evidence DIR [--evidence-answers]] [--ca-file PEM]\n"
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
        "  /exit                  quit\n"
        "Ctrl+C cancels a network operation in progress (model decoding is not interruptible).\n";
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
    if (!o.model.empty()) {
        nanshe::engine::llama::GpuOffloadPolicy policy;
        policy.layers = o.gpu_layers;
        if (!nanshe::engine::llama::valid_gpu_policy(policy)) { std::cerr << "[Nanshe] invalid --gpu-layers\n"; return 2; }
        const auto profile = o.profile == "qwen" ? nanshe::engine::llama::ConversationModelProfile::Qwen4
                                                 : nanshe::engine::llama::ConversationModelProfile::Granite33;
        engine = std::make_unique<nanshe::engine::llama::GraniteConversationEngine>(profile, policy);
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
    auto infer = [&](const std::string& prompt, std::string& answer, std::string& error) -> bool {
        if (!engine) { error = "no local model loaded (start with --model MODEL.gguf)"; return false; }
        try { answer = engine->predict_next_sequence(prompt); return true; }
        catch (const nanshe::core::InferenceFailure& f) {
            static const char* names[] = {"none", "invalid-input", "model-unavailable", "format-rejected (model does not match the selected profile/template)",
                                          "context-limit", "backend-error", "empty-output", "unsafe-output", "output-too-large"};
            const auto i = static_cast<std::size_t>(f.code());
            error = std::string("inference failed: ") + (i < sizeof names / sizeof names[0] ? names[i] : "unknown");
        }
        catch (const std::exception& e) { error = std::string("inference failed: ") + e.what(); }
        return false;
    };
#else
    if (!o.model.empty()) std::cout << "[Nanshe] this build has no local model engine (configure with -DNANSHE_ENABLE_LLAMA=ON); research-only mode\n";
    auto infer = [&](const std::string&, std::string&, std::string& error) -> bool {
        error = "this build has no local model engine (configure with -DNANSHE_ENABLE_LLAMA=ON)"; return false;
    };
#endif
    journal.write("start", "\"model\":\"" + json_escape(model_label) + "\",\"online\":" + (gate.online() ? "true" : "false") +
                  ",\"provider\":\"" + json_escape(session.provider()->id()) + "\"");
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
        if (line.rfind("/ask ", 0) == 0) {
            const std::string q = trim(line.substr(5));
            std::vector<nanshe::research::PromptSource> ps;
            for (const auto& s : session.sources()) ps.push_back({s.number, s.title, s.host, s.text});
            const auto g = nanshe::research::build_grounded_prompt(q, ps);
            if (!g.ok) { std::cout << "[Nanshe] cannot ask: " << g.why << "\n"; continue; }
            std::string answer, error;
            const auto t0 = now_ms();
            const bool ok = infer(g.text, answer, error);
            const auto ms = now_ms() - t0;
            std::string used;
            for (const auto n : g.used) used += (used.empty() ? "" : ",") + std::to_string(n);
            const std::vector<std::uint8_t> qb(q.begin(), q.end());
            std::string fields = "\"question_sha256\":\"" + sha_hex(qb) + "\",\"prompt_bytes\":" + std::to_string(g.text.size()) + ",\"sources\":[" + used + "],\"ok\":" +
                                 (ok ? "true" : "false") + ",\"latency_ms\":" + std::to_string(ms) + ",\"answer_bytes\":" + std::to_string(answer.size());
            if (!ok) fields += ",\"error\":\"" + json_escape(error) + "\"";
            if (journal.answers()) fields += ",\"question\":\"" + json_escape(q) + "\",\"answer\":\"" + json_escape(answer) + "\"";
            journal.write("ask", fields);
            if (!ok) { std::cout << "[Nanshe] " << error << "\n"; continue; }
            std::cout << "[Nanshe] grounded answer (local model, " << ms << " ms; NOT fact-verified):\n" << answer << "\nSources given to the model:\n";
            for (const auto n : g.used) for (const auto& s : session.sources()) if (s.number == n)
                std::cout << "  [" << n << "] " << s.title << " - " << s.final_url << " (fetched " << s.fetched_utc << ", sha256 " << s.digest_hex.substr(0, 16) << "...)\n";
            continue;
        }
        if (line[0] == '/') { std::cout << "[Nanshe] unknown command; /help\n"; continue; }
        // ordinary local conversation (offline-capable)
        std::string answer, error;
        const auto t0 = now_ms();
        const bool ok = infer(line, answer, error);
        const auto ms = now_ms() - t0;
        std::string fields = "\"ok\":" + std::string(ok ? "true" : "false") + ",\"prompt_bytes\":" + std::to_string(line.size()) + ",\"latency_ms\":" + std::to_string(ms) +
                             ",\"answer_bytes\":" + std::to_string(answer.size()) + ",\"online\":" + (gate.online() ? "true" : "false");
        if (!ok) fields += ",\"error\":\"" + json_escape(error) + "\"";
        if (journal.answers()) fields += ",\"prompt\":\"" + json_escape(line) + "\",\"answer\":\"" + json_escape(answer) + "\"";
        journal.write("chat", fields);
        if (!ok) { std::cout << "[Nanshe] " << error << "\n"; continue; }
        std::cout << "[Nanshe] (" << ms << " ms, local model, offline knowledge only) " << answer << "\n";
    }
    journal.write("exit", "");
    std::cout << "[Nanshe] bye\n";
    return 0;
}
