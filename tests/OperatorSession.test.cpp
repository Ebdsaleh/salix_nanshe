// Shared operator commands (nanshe-research and Windows chat-tools): deterministic contract tests
// through the REAL InferenceWorker with a fake typed engine, real temporary folders and a fake
// VCCC delivery built with Nanshe's SDP1 encoder. No model, network or VCCC code.
#include <cli/OperatorSession.h>
#include <core/ITypedEngine.h>
#include <datapacket/DataPacket.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace dp = salix::datapacket;
namespace rc = nanshe::consignment;
using namespace nanshe::operator_session;
using nanshe::core::GenerationResult;
using nanshe::core::TurnOutcome;

namespace {
fs::path base() {
    static const fs::path p = fs::temp_directory_path() /
        ("nanshe_opsess_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    return p;
}
void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << bytes;
}
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool has(const std::string& out, const std::string& want) {
    if (out.find(want) != std::string::npos) return true;
    std::cerr << "missing: " << want << "\n---\n" << out << "\n---\n";
    return false;
}

struct Engine final : nanshe::core::IEngine, nanshe::core::ITypedEngine {
    std::atomic<int> stages{0}, turns{0}, records{0};
    std::atomic<bool>* cancel_on_first = nullptr;
    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string&) override { return "legacy"; }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
    GenerationResult generate_turn(std::string_view, const nanshe::core::TypedTurnOptions&) override { ++turns; return {}; }
    GenerationResult generate_stage(std::string_view system, std::string_view user, const nanshe::core::TypedTurnOptions& o) override {
        GenerationResult g;
        g.intent = o.intent;
        if (++stages == 1 && cancel_on_first) {
            cancel_on_first->store(true);
            while (!(o.cancel && o.cancel->load())) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            g.outcome = TurnOutcome::Cancelled;
            g.stop = nanshe::core::StopReason::Cancelled;
            return g;
        }
        g.outcome = TurnOutcome::Completed;
        g.stop = nanshe::core::StopReason::ModelEog;
        g.counters.prompt_tokens = 120;
        g.counters.sampled = 12;
        const std::string u(user);
        if (system == nanshe::bicp::stage_system(nanshe::bicp::Phase::Synthesize)) {
            g.body = "Answer from the notes [S1 L1].";
        } else {
            const auto p = u.find("\nL");
            const auto bar = u.find("| ", p);
            const auto eol = u.find('\n', bar);
            g.body = "QUOTE " + u.substr(p + 1, bar - p - 1) + ": " + u.substr(bar + 2, eol - bar - 2);
        }
        return g;
    }
    bool record_turn(std::string_view, std::string_view, bool) override { ++records; return true; }
};

struct Harness {
    Engine* engine = nullptr;
    std::unique_ptr<nanshe::core::InferenceWorker> worker;
    std::ostringstream out;
    std::atomic<bool> cancel{false};
    std::vector<std::string> recorded;
    std::vector<std::string> journal;
    std::unique_ptr<OperatorSession> s;
    explicit Harness(OperatorConfig cfg, bool with_worker = true) {
        if (with_worker) {
            auto e = std::make_unique<Engine>();
            engine = e.get();
            worker = std::make_unique<nanshe::core::InferenceWorker>(std::move(e), 1, 1024);
        }
        OperatorHooks h;
        h.recorded = [this](const std::string& u, const std::string&, bool) { recorded.push_back(u); };
        h.journal = [this](const std::string& k, const std::string&) { journal.push_back(k); };
        s = std::make_unique<OperatorSession>(cfg, h, worker.get(), out, cancel);
    }
    ~Harness() { if (worker) worker->stop_and_join(nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending); }
    std::string take() { std::string t = out.str(); out.str(""); return t; }
};

OperatorConfig cfg_for(const fs::path& root) {
    OperatorConfig c;
    c.source_root = root.string();
    c.model_label = "fake-engine";
    return c;
}

std::vector<std::uint8_t> packet(dp::PacketKind kind, std::uint64_t corr, const std::string& mime, const std::string& payload) {
    dp::Packet p;
    p.kind = kind;
    p.correlation_id = corr;
    p.mime = mime;
    p.payload.assign(payload.begin(), payload.end());
    p.content_sha256 = dp::sha256(p.payload);
    std::vector<std::uint8_t> w;
    dp::encode_packet(p, w);
    return w;
}
// Writes a VCCC-shaped delivery (format per VCCC dev@6ed2d30) for `req`, accepting every item.
fs::path fake_delivery(const fs::path& where, const rc::ResearchRequest& req, const std::vector<std::string>& bytes) {
    const fs::path d = where / ("consignment-" + std::to_string(req.manifest_id) + "-" + std::to_string(req.correlation));
    fs::create_directories(d);
    std::ostringstream s;
    s << "VCCC-RCR 1\nmanifest " << req.manifest_id << "\ncorrelation " << req.correlation << "\nmanifest-sha256 "
      << rc::to_hex(rc::manifest_digest(req)) << "\napprover nadir\npurpose " << req.purpose
      << "\ninspector fixture-inspector/1 (test marker only; NOT a malware scan)\nsource-adapter fake/1\nstarted-utc-ms 1\nfinished-utc-ms 2\nsummary accepted="
      << req.items.size() << " rejected=0 indeterminate=0\n";
    for (std::size_t i = 0; i < req.items.size(); ++i) {
        const auto& it = req.items[i];
        const std::vector<std::uint8_t> b(bytes[i].begin(), bytes[i].end());
        s << "item " << it.id << " Accepted accepted size=" << b.size() << " sha256=" << rc::to_hex(dp::sha256(b)) << " mime=" << it.mime
          << " source=" << it.source_key() << "\n";
        const auto w = packet(dp::PacketKind::PassiveText, req.correlation, it.mime, bytes[i]);
        std::ofstream f(d / ("item-" + std::to_string(it.id) + ".sdp1"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size()));
    }
    s << "end\n";
    const auto w = packet(dp::PacketKind::ConsignmentReport, req.correlation, "text/plain", s.str());
    std::ofstream f(d / "report.sdp1", std::ios::binary);
    f.write(reinterpret_cast<const char*>(w.data()), static_cast<std::streamsize>(w.size()));
    return d;
}
rc::ResearchRequest parse_issued(const std::string& out) {
    // The canonical manifest is printed between "VCCC-RCM 1" and "[Nanshe] manifest-sha256".
    const auto a = out.find("VCCC-RCM 1\n");
    const auto b = out.find("[Nanshe] manifest-sha256", a);
    rc::ResearchRequest r;
    std::string e;
    rc::parse_manifest(out.substr(a, b - a), r, e);
    return r;
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    {"opsess_staged_over_local_files_records_once", [] {
        const fs::path root = base() / "staged";
        put(root / "math.cpp", "int add(int a, int b) {\n    return a + b;\n}\n");
        put(root / "main.cpp", "int main() {\n    return add(2, 3);\n}\n");
        Harness h(cfg_for(root));
        const bool a = h.s->handle("/add math.cpp") && h.s->handle("/add main.cpp") && h.s->handle("/files");
        const std::string added = h.take();
        const bool b = h.s->handle("/staged How does main use add?");
        const std::string staged = h.take();
        h.s->handle("/show S1 L1-L2");
        const std::string shown = h.take();
        h.s->handle("/show S9 L1");
        const std::string bad = h.take();
        return a && b && has(added, "[Nanshe] added [1] math.cpp (cxx, ") && has(added, "  [2] main.cpp") &&
               has(staged, "stage 1 observe S1 L1-L3 (math.cpp): outcome=completed") && has(staged, "staged status: outcome=completed scope=qualified units_read=2/2 calls=4 rechecks=1") &&
               has(staged, "conversation: this question and a bounded excerpt of the answer were added as one exchange") &&
               has(shown, "  L1| int add(int a, int b) {") && has(bad, "usage: /show") && h.engine->turns == 0 && h.engine->records == 1 &&
               h.recorded.size() == 1 && h.recorded[0] == "(staged reading of S1 math.cpp; S2 main.cpp;) How does main use add?" &&
               h.journal.size() == 3 && h.journal[2] == "staged"; }},
    {"opsess_only_its_commands_are_consumed", [] {
        Harness h(cfg_for(base()));
        return !h.s->handle("hello") && !h.s->handle("/file README.md") && !h.s->handle("/web willow") && !h.s->handle("/save x") &&
               !h.s->handle("/exit") && !h.s->handle("/addendum") && h.s->handle("/files") && h.s->handle("/consignments") &&
               h.s->handle("/request") && h.take().find("usage: /request") != std::string::npos; }},
    {"opsess_refusals_fail_closed", [] {
        const fs::path root = base() / "refuse";
        put(root / "ok.txt", "fine\n");
        put(base() / "secret.txt", "secret\n");
        put(root / "bin.dat", std::string("\x7f" "ELF....", 8));
        Harness h(cfg_for(root));
        h.s->handle("/add ../secret.txt");
        h.s->handle("/add bin.dat");
        h.s->handle("/consignment import ..");
        h.s->handle("/add NUL");                       // ERIDU R02: Windows device names refused by name
        h.s->handle("/consignment import aux");
        h.s->handle("/consignment ack con.sdp1");
        h.s->handle("/staged anything?");
        const std::string out = h.take();
        Harness nomodel(cfg_for(root), false);
        nomodel.s->handle("/add ok.txt");
        nomodel.s->handle("/staged anything?");
        const std::string nm = nomodel.take();
        return has(out, "cannot add ../secret.txt: outside the source root") && has(out, "cannot add bin.dat: refused: unsupported-modality") &&
               has(out, "cannot import ..: outside the source root") &&
               has(out, "cannot add NUL: Windows reserved device name (NUL), not a file") &&
               has(out, "cannot import aux: Windows reserved device name (aux), not a file") &&
               has(out, "cannot read acknowledgement con.sdp1: Windows reserved device name (con.sdp1), not a file") && has(out, "nothing to read") &&
               has(nm, "no local model loaded") && h.engine->stages == 0; }},
    {"opsess_request_issue_manifest_only_and_consignment_flow", [] {
        const fs::path root = base() / "flow";
        const fs::path manifests = base() / "flow_manifests";
        fs::create_directories(manifests);
        OperatorConfig c = cfg_for(root);
        c.manifest_dir = manifests.string();                 // chat-tools: private folder, no ledger file
        fs::create_directories(root);
        Harness h(c);
        h.s->handle("/request new lichen notes");
        h.s->handle("/request add local notes.txt text/plain 4096");
        h.s->handle("/request add local ../x.txt text/plain");
        h.s->handle("/request issue");
        const std::string issued = h.take();
        const rc::ResearchRequest req = parse_issued(issued);
        const fs::path mfile = manifests / rc::manifest_file_name(req);
        fake_delivery(root, req, {"Sample 4 grew 2 mm.\n"});
        const std::string folder = "consignment-" + std::to_string(req.manifest_id) + "-" + std::to_string(req.correlation);
        h.s->handle("/consignment import " + folder);
        const std::string imported = h.take();
        h.s->handle("/consignment import " + folder);
        const std::string again = h.take();
        h.s->handle("/consignments");
        const std::string listed = h.take();
        h.s->handle("/staged How much did sample 4 grow?");
        const std::string staged = h.take();
        return has(issued, "item refused: item 2: local path must not contain . or .. parts") && has(issued, "[Nanshe] manifest written: ") &&
               has(issued, "remembered for this session only") && slurp(mfile) == rc::canonical_manifest(req) &&
               !fs::exists(manifests / rc::kLedgerFileName) && has(imported, ": admitted - 1 of 1 item(s) accepted by VCCC and verified") &&
               has(imported, "NANSHE-RCA 1") && has(again, "already-admitted") && has(listed, "item 1 local:notes.txt (text/plain, 20 bytes)") &&
               has(staged, "VCCC consignment " + std::to_string(req.manifest_id)) && has(staged, "staged status: outcome=completed"); }},
    {"opsess_persistent_ledger_mode", [] {
        const fs::path root = base() / "persist";
        const fs::path ev = base() / "persist_ev";
        fs::create_directories(root);
        fs::create_directories(ev);
        OperatorConfig c = cfg_for(root);
        c.ledger_dir = ev.string();
        std::string err;
        rc::ResearchRequest req;
        {
            Harness h(c);
            if (!h.s->start(err)) return false;
            h.s->handle("/request new persisted request");
            h.s->handle("/request add local a.txt text/plain 100");
            h.s->handle("/request issue");
            req = parse_issued(h.take());
            fake_delivery(root, req, {"alpha\n"});
            h.s->import_consignment("consignment-" + std::to_string(req.manifest_id) + "-" + std::to_string(req.correlation));
        }
        Harness h2(c);
        const bool started = h2.s->start(err);
        const std::string boot = h2.take();
        h2.s->import_consignment("consignment-" + std::to_string(req.manifest_id) + "-" + std::to_string(req.correlation));
        const std::string again = h2.take();
        put(ev / rc::kLedgerFileName, "NANSHE-RCL 2\n");
        Harness h3(c);
        const bool refused = !h3.s->start(err);
        return started && has(boot, "request ledger: 1 request(s) loaded") && has(again, "already-admitted") &&
               has(again, "verified items loaded again for reading") && h2.s->consigned_count() == 1 && refused &&
               err.find("request ledger refused") != std::string::npos; }},
    {"opsess_cancel_during_staged_task", [] {
        const fs::path root = base() / "cancel";
        put(root / "a.txt", "one\n");
        put(root / "b.txt", "two\n");
        Harness h(cfg_for(root));
        h.engine->cancel_on_first = &h.cancel;
        h.s->handle("/add a.txt");
        h.s->handle("/add b.txt");
        h.take();
        h.s->handle("/staged what?");
        const std::string out = h.take();
        return has(out, "CANCELLED: the text above is not a finished answer.") && has(out, "outcome=cancelled") &&
               h.engine->stages == 1 && h.engine->records == 0 && h.recorded.empty(); }},
    {"opsess_real_vccc_exchange_ack", [] {
        // A real exchange captured by VCCC (dev@3c73867, tests/linux_nanshe_fixtures; data only):
        // Nanshe test@869e6d7 issued the .rcm; VCCC delivered and acknowledged it.
        const fs::path fx = NANSHE_VCCC_EXCHANGE_FIXTURE;
        const std::string ack = "ack-17979547671-17979547677861.sdp1";
        Harness h(cfg_for(fx));
        const bool bound = h.s->issue_manifest_file("request-17979547671-17979547677861.rcm");
        const bool before = h.s->check_acknowledgement(ack);
        const std::string b = h.take();
        const bool imported = h.s->import_consignment("consignment-17979547671-17979547677861");
        const std::string imp = h.take();
        const bool after = h.s->check_acknowledgement(ack);
        const std::string a = h.take();
        h.s->import_consignment("consignment-17979547671-17979547677861");
        const std::string again = h.take();
        // Byte-identical to the receipts real nanshe-research test@869e6d7 wrote for this exchange
        // (fixture journal): VCCC's receipt consumer checks exactly these.
        const std::string head = "NANSHE-RCA 1\nmanifest 17979547671\ncorrelation 17979547677861\nmanifest-sha256 "
                                 "e763723fa57acadde0c0e53b8e492d36fbc1bcd97db396c5259c97a5bfce6847\n";
        const std::string fp = "error none\nfingerprint 85f76e0e41399e43dea1cefe15aff32a943ce56191cd7d413601a102c90a1260\n";
        const std::string held = "item 3 not-admitted Indeterminate instruction-like-text\nend\n";
        const bool receipts_match =
            has(imp, head + "outcome partial\n" + fp +
                         "item 1 admitted sha256=3b28b719928335c344b89a27a1379ae1321e488366647b5b3a8363d1ffa226d7\n"
                         "item 2 admitted sha256=0b139b38a025815502ba588fa8b7f24f73e8decadd48c37f543176000769c202\n" + held) &&
            has(again, head + "outcome already-admitted\n" + fp + held) && has(again, "previously admitted item 1");
        Harness other(cfg_for(fx));
        const bool foreign = other.s->check_acknowledgement(ack);
        const std::string f = other.take();
        return receipts_match && bound && before && imported && after && !foreign && has(b, ": bound - bound to the request this Nanshe issued") &&
               has(b, "VCCC says: delivered (accepted=2 rejected=0 indeterminate=1), approver nadir") &&
               has(b, "delivery consignment-17979547671-17979547677861: not imported in this session; /consignment import its delivery folder") &&
               has(imp, ": partial") && has(a, "report digest matches the delivery imported in this session") &&
               a.find("another form") == std::string::npos && has(f, ": unknown-request - this Nanshe did not issue manifest e763723fa57acadd") &&
               has(a, "admits nothing and is not authentication") && h.s->consigned_count() == 1; }},
    {"opsess_ack_forgeries_refused", [] {
        const fs::path fx = NANSHE_VCCC_EXCHANGE_FIXTURE;
        const fs::path root = base() / "forge";
        fs::create_directories(root);
        fs::copy(fx, root, fs::copy_options::recursive);
        const std::string ackname = "ack-17979547671-17979547677861.sdp1";
        const std::string wire = slurp(root / ackname);
        dp::Packet p;
        std::vector<std::uint8_t> w(wire.begin(), wire.end());
        if (!dp::decode_packet(w, p)) return false;
        const std::string text(p.payload.begin(), p.payload.end());
        auto reseal = [&](const std::string& name, std::string t, std::uint64_t corr) {
            const auto v = packet(dp::PacketKind::ConsignmentReport, corr, "text/vnd.vccc.rca", t);
            put(root / name, std::string(v.begin(), v.end()));
        };
        auto swap = [](std::string t, const std::string& a, const std::string& b) { t.replace(t.find(a), a.size(), b); return t; };
        reseal("ack-1-1.sdp1", text, p.correlation_id);                                          // renamed
        put(root / "flipped" / ackname, swap(wire, "nadir", "nadiR"));                             // content digest breaks
        fs::create_directories(root / "noncanon");
        reseal("noncanon/" + ackname, swap(text, " rejected=", "  rejected="), p.correlation_id);
        put(base() / "outside.sdp1", wire);
        fs::create_directories(root / "corr");
        reseal("corr/" + ackname, text, p.correlation_id + 1);
        const std::string rep = text.substr(text.find("report-sha256 ") + 14, 64);
        fs::create_directories(root / "report");
        reseal("report/" + ackname, swap(text, rep, std::string(64, 'a')), p.correlation_id);
        fs::create_directories(root / "kind");
        {
            const auto v = packet(dp::PacketKind::PassiveText, p.correlation_id, "text/vnd.vccc.rca", text);
            put(root / "kind" / ackname, std::string(v.begin(), v.end()));
        }
        Harness h(cfg_for(root));
        h.s->issue_manifest_file("request-17979547671-17979547677861.rcm");
        h.s->import_consignment("consignment-17979547671-17979547677861");
        h.take();
        const bool r1 = h.s->check_acknowledgement("ack-1-1.sdp1");
        const bool r2 = h.s->check_acknowledgement("flipped/" + ackname);
        const bool r3 = h.s->check_acknowledgement("noncanon/" + ackname);
        const bool r4 = h.s->check_acknowledgement("corr/" + ackname);
        const bool r5 = h.s->check_acknowledgement("report/" + ackname);
        const bool r6 = h.s->check_acknowledgement("kind/" + ackname);
        const bool r7 = h.s->check_acknowledgement("../outside.sdp1");
        const std::string out = h.take();
        return !r1 && !r2 && !r3 && !r4 && !r5 && !r6 && !r7 && has(out, "ack-1-1.sdp1: mismatch - file name differs from the acknowledged ids") &&
               has(out, "refused: not a valid SDP1 packet (framing or content digest)") && has(out, "refused: acknowledgement is not in canonical form") &&
               has(out, "refused: packet correlation differs from the acknowledgement") &&
               has(out, ": mismatch - report digest differs from the delivery imported in this session") &&
               has(out, "refused: not a VCCC acknowledgement packet") && has(out, "outside the source root") && h.s->consigned_count() == 1; }},
    {"opsess_show_reference_parser", [] {
        // ERIDU NANSHE-ERIDU-C4996-R01: /show used sscanf (MSVC C4996 under /W4 /WX). The bounded
        // parser keeps every valid form and refuses what sscanf silently accepted.
        struct Good { const char* text; unsigned s, a, b; };
        const Good good[] = {{"S2 L4-L9", 2, 4, 9}, {"[S2 L4-L9]", 2, 4, 9}, {"S1 L3", 1, 3, 3}, {"[S1 L3]", 1, 3, 3},
                             {"S12   L100-L300", 12, 100, 300}, {"S3\tL7", 3, 7, 7}, {"S02 L05-L05", 2, 5, 5},
                             {"S999999999 L999999999", 999999999u, 999999999u, 999999999u}};
        const char* bad[] = {"", "S", "S2", "S2 L", "S2 L4-", "S2 L4-L", "S2L4", "S2 L4 -L9", "S2 L4- L9", "S2 L4-9",
                             "S0 L1", "S1 L0", "S1 L0-L3", "S1 L5-L4", "S-1 L1", "S1 L-1", "S1 L+1", "s1 l1", "S1 l1",
                             "S1 L1-L2x", "S1 L1 extra", " S1 L1", "S1 L1 ", "[S1 L1", "S1 L1]", "[[S1 L1]]",
                             "S1234567890 L1", "S1 L4294967296", "S1 L99999999999999999999", "S1 L1-L4294967297", "S\xD9\xA1 L1"};
        bool ok = true;
        for (const auto& g : good) {
            LineRef r;
            if (!parse_line_ref(g.text, r) || r.source != g.s || r.first != g.a || r.last != g.b) { std::cerr << "rejected or wrong: " << g.text << "\n"; ok = false; }
        }
        for (const char* b : bad) {
            LineRef r{7, 7, 7};
            if (parse_line_ref(b, r) || r.source || r.first || r.last) { std::cerr << "accepted or left output set: '" << b << "'\n"; ok = false; }
        }
        // Through the session: valid forms still print exact lines; malformed ones print usage.
        const fs::path root = base() / "show";
        put(root / "a.txt", "one\ntwo\nthree\n");
        Harness h(cfg_for(root));
        h.s->handle("/add a.txt");
        h.s->handle("/staged what is in a?");
        h.take();
        h.s->handle("/show [S1 L2-L3]");
        const std::string shown = h.take();
        h.s->handle("/show S1 L-1");
        h.s->handle("/show S1 L2-L3 junk");
        h.s->handle("/show S1 L4");
        const std::string refused = h.take();
        std::size_t usages = 0;
        for (std::size_t at = refused.find("usage: /show"); at != std::string::npos; at = refused.find("usage: /show", at + 1)) ++usages;
        return ok && has(shown, "  L2| two") && has(shown, "  L3| three") && shown.find("L1|") == std::string::npos && usages == 3; }},
    {"ack_parser_strict", [] {
        rc::Ack a;
        a.manifest_id = 7; a.correlation = 9; a.outcome = "refused";
        a.request_sha256 = std::string(64, 'b'); a.manifest_sha256 = std::string(64, 'c');
        a.approver = "nadir"; a.delivery = "-"; a.report_sha256 = "-"; a.detail = "not approved";
        const std::string t = rc::canonical_ack(a);
        rc::Ack back;
        std::string e;
        const bool ok = rc::parse_ack(t, back, e) && back.outcome == "refused" && back.detail == "not approved";
        auto bad = [&](std::string x, const std::string& why) {
            rc::Ack o;
            std::string err;
            if (rc::parse_ack(x, o, err)) { std::cerr << "accepted: " << x << "\n"; return false; }
            if (err.find(why) == std::string::npos) { std::cerr << "error '" << err << "' lacks '" << why << "'\n"; return false; }
            return true;
        };
        auto sw = [&](const std::string& f, const std::string& r) { std::string x = t; x.replace(x.find(f), f.size(), r); return x; };
        std::uint64_t m = 0, c = 0;
        return ok && bad(sw("VCCC-RCA 1", "VCCC-RCA 2"), "unknown acknowledgement version") && bad(sw("outcome refused", "outcome delivered"), "present exactly when delivered") &&
               bad(sw("outcome refused", "outcome approved"), "unknown outcome") && bad(sw("manifest 7", "manifest 07"), "bad ids") &&
               bad(sw("manifest 7", "manifest 0"), "bad ids") && bad(sw("summary accepted=0", "summary accepted=17"), "bad summary line") &&
               bad(sw("detail not approved", "detail not\x01approved"), "control or non-ASCII") && bad(t.substr(0, t.size() - 1), "ending is wrong") &&
               bad(sw("end\n", "end\nextra\n"), "11 fields and end") && bad(sw("\nsummary", "\r\nsummary"), "control") &&
               bad(sw("request-sha256 b", "request-sha256 B"), "bad request or manifest digest") && bad(sw(" rejected=", "  rejected="), "canonical form") &&
               rc::parse_ack_file_name("ack-7-9.sdp1", m, c) && m == 7 && c == 9 && !rc::parse_ack_file_name("ack-7-9.sdp1.bak", m, c) &&
               !rc::parse_ack_file_name("ack-07-9.sdp1", m, c) && !rc::parse_ack_file_name("ack--9.sdp1", m, c); }},
}; }
} // namespace

int main(int argc, char** argv) {
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    std::error_code ec;
    fs::remove_all(base(), ec);
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}
