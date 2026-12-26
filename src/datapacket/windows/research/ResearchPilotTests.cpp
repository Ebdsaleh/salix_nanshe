// M01 Windows research pilot tests. DNS and hop transport are scripted in memory.
// set_factories_for_test is the explicit test adapter; it is not a shipping input.
#include "ResearchPilot.h"
#include <cli/LiveReadingPort.h>
#include <datapacket/DataPacket.h>
#include <datapacket/Manifest.h>
#include <datapacket/MonotonicClock.h>
#include <datapacket/Sha256.h>
#include <net/LiveFetcher.h>
#include <research/GroundedPrompt.h>
#include <research/HtmlText.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace salix::datapacket;
using namespace nanshe;
using nanshe::win_research::OperationScope;
using nanshe::win_research::PilotStatus;
using nanshe::win_research::ResearchPilot;

namespace {

class FakeClock final : public IMonotonicClock {
public:
    std::uint64_t now_ms() const override { return now_; }
    void advance(std::uint64_t ms) { now_ += ms; }
private:
    std::uint64_t now_ = 1000;
};

struct Served {
    std::uint16_t status = 200;
    std::string mime = "text/html";
    std::string body;
};

struct World {
    std::map<std::string, std::vector<std::string>> dns;
    std::map<std::string, Served> pages;
    int resolves = 0, opens = 0, closes = 0;
};

class ScriptedResolver final : public IResolver {
public:
    explicit ScriptedResolver(World& w) : w_(w) {}
    ResolveStatus resolve(const std::string& host, ResolverAnswer& out) override {
        ++w_.resolves;
        out = ResolverAnswer{};
        auto it = w_.dns.find(host);
        if (it == w_.dns.end()) return ResolveStatus::NotFound;
        out.addresses = it->second;
        return ResolveStatus::Ok;
    }
private:
    World& w_;
};

class ScriptedTransport final : public net::INativeHopTransport {
public:
    explicit ScriptedTransport(World& w) : w_(w) {}
    void arm() override {}
    net::TransportFailure last_failure() const noexcept override { return net::TransportFailure::None; }
    const std::vector<net::NetHopEvidence>& evidence() const noexcept override { return ev_; }
    bool ready() const noexcept override { return true; }
    bool open(const HopDial& dial, HopResponse& r) override {
        ++w_.opens;
        auto it = w_.pages.find(dial.url);
        r = HopResponse{};
        r.peer_ip = dial.address;
        r.tls_chain_validated = r.tls_hostname_validated = true;
        r.tls_server_name = dial.host;
        if (it == w_.pages.end()) {
            r.status = 404;
            r.mime = "text/html";
            body_.clear();
            pos_ = 0;
            return true;
        }
        const Served& s = it->second;
        r.status = s.status;
        r.mime = s.mime;
        r.has_declared_length = true;
        r.declared_length = s.body.size();
        body_ = s.body;
        pos_ = 0;
        net::NetHopEvidence e;
        e.host = dial.host;
        e.dialed_ip = dial.address;
        e.peer_ip = r.peer_ip;
        e.status = s.status;
        ev_.push_back(e);
        return true;
    }
    StreamRead read(std::uint8_t* buf, std::size_t cap) override {
        StreamRead sr;
        if (pos_ >= body_.size()) { sr.state = StreamState::EndOfStream; return sr; }
        const std::size_t n = std::min<std::size_t>({cap, body_.size() - pos_, 4096});
        std::memcpy(buf, body_.data() + pos_, n);
        pos_ += n;
        sr.state = StreamState::Data;
        sr.count = n;
        return sr;
    }
    void close() override { ++w_.closes; }
private:
    World& w_;
    std::string body_;
    std::size_t pos_ = 0;
    std::vector<net::NetHopEvidence> ev_;
};

std::string read_fixture(const char* name) {
    const std::string path = std::string(NANSHE_WIN_RESEARCH_FIXTURES) + "/" + name;
    std::ifstream in(path, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

const std::string kSearchUrl =
    "https://en.wikipedia.org/w/api.php?action=query&list=search&format=json&formatversion=2&utf8=1&srprop=snippet&srlimit=5&srsearch=willow";

struct Rig {
    World world;
    FakeClock clock;
    net::SessionAttestation keys;
    NonceLedger ledger;
    net::OnlineGate gate;
    std::unique_ptr<net::LiveReadingFetcher> fetcher;
    std::unique_ptr<cli::LiveReadingPort> port;
    std::unique_ptr<ResearchPilot> pilot;
    std::atomic<bool> cancel{false};
    OperationScope scope{"conv-a", "op-1", 1};

    Rig()
        : keys(net::make_session_attestation(clock)),
          ledger(clock, ReplayPolicy{}) {
        fetcher = std::make_unique<net::LiveReadingFetcher>(gate, *keys.signer, clock);
        fetcher->set_factories_for_test(
            [this](const std::atomic<bool>&) { return std::make_unique<ScriptedResolver>(world); },
            [this](const IMonotonicClock&, const std::atomic<bool>&, const net::TransportSettings&) {
                return std::make_unique<ScriptedTransport>(world);
            });
        port = std::make_unique<cli::LiveReadingPort>(gate, *fetcher);
        pilot = std::make_unique<ResearchPilot>(*port, *keys.verifier, ledger, clock);
        world.dns["en.wikipedia.org"] = {"185.15.59.224"};
        gate.enable();
    }

    void serve_willow(const std::string& html) {
        world.pages[kSearchUrl] = Served{200, "application/json", read_fixture("willow_search.json")};
        world.pages["https://en.wikipedia.org/wiki/Willow"] = Served{200, "text/html", html};
        world.pages["https://en.wikipedia.org/wiki/Salix_alba"] =
            Served{200, "text/html", "<html><head><title>Salix alba</title></head><body><p>White willow.</p></body></html>"};
    }
};

bool no_citation(const ResearchPilot& p) { return p.citation() == nullptr; }

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };

std::vector<Case> cases() {
    return {
        {"consent_text", [] {
            Rig g;
            g.serve_willow(read_fixture("willow.html"));
            if (g.pilot->bind_scope(g.scope) != PilotStatus::Held) return false;
            if (g.pilot->propose("  willow  ") != PilotStatus::Proposed) return false;
            const auto* prop = g.pilot->proposal();
            if (!prop || prop->provider != "wikipedia" || prop->query != "willow" || prop->exposure.empty()) return false;
            if (g.pilot->search(g.scope, g.cancel) != PilotStatus::Refusal) return false;
            if (g.world.resolves != 0 || g.world.opens != 0 || !no_citation(*g.pilot)) return false;
            if (g.pilot->bind_scope(g.scope) != PilotStatus::Held) return false;
            if (g.pilot->propose("willow") != PilotStatus::Proposed) return false;
            if (g.pilot->consent(g.scope) != PilotStatus::Consented) return false;
            if (g.pilot->search(g.scope, g.cancel) != PilotStatus::Searched) {
                std::cerr << g.pilot->detail() << "\n";
                return false;
            }
            if (g.pilot->select(g.scope, 0) != PilotStatus::Selected) return false;
            if (g.pilot->read_selected(g.scope, g.cancel) != PilotStatus::CitationReady) {
                std::cerr << g.pilot->detail() << "\n";
                return false;
            }
            const auto* cite = g.pilot->citation();
            if (!cite) return false;
            const std::string html = read_fixture("willow.html");
            const auto raw = sha256(reinterpret_cast<const std::uint8_t*>(html.data()), html.size());
            const std::string raw_hex = research::hex_digest(raw);
            const auto extracted = research::html_to_text(html, 32768);
            const std::string excerpt = research::relevant_excerpt(extracted.text, "willow", 400);
            const auto ex = sha256(reinterpret_cast<const std::uint8_t*>(excerpt.data()), excerpt.size());
            const std::string ex_hex = research::hex_digest(ex);
            const std::string literal =
                "SOURCE [1]\nTITLE: Willow - Wikipedia\nURL: https://en.wikipedia.org/wiki/Willow\nRAW-SHA256: " +
                raw_hex + "\nEXCERPT-SHA256: " + ex_hex + "\nQUOTE:\n" + excerpt + "\n";
            const bool hashes = cite->raw_digest_hex == raw_hex && cite->excerpt_digest_hex == ex_hex &&
                                cite->raw_digest_hex != cite->excerpt_digest_hex;
            const bool text = cite->citation == literal && cite->excerpt.find("genus Salix") != std::string::npos;
            const auto* journal = g.pilot->journal();
            bool packets = journal && journal->size() == 2;
            if (packets) {
                DataPacketManifest m;
                packets = decode_manifest((*journal)[0].dpm1, m) && decode_manifest((*journal)[1].dpm1, m) &&
                          !(*journal)[0].dpr1.empty() && !(*journal)[1].dpr1.empty() &&
                          (*journal)[1].packet_sha256.size() == 1 &&
                          (*journal)[1].packet_sha256.front() == raw_hex;
            }
            return hashes && text && packets && g.world.opens == 2 && g.world.opens == g.world.closes;
        }},
        {"offline_no_calls", [] {
            Rig g;
            g.gate.disable();
            g.serve_willow(read_fixture("willow.html"));
            g.pilot->bind_scope(g.scope);
            g.pilot->propose("willow");
            g.pilot->consent(g.scope);
            const auto st = g.pilot->search(g.scope, g.cancel);
            return st == PilotStatus::Offline && g.world.resolves == 0 && g.world.opens == 0 && no_citation(*g.pilot);
        }},
        {"expired_or_wrong_scope", [] {
            Rig g;
            g.serve_willow(read_fixture("willow.html"));
            g.pilot->bind_scope(g.scope);
            g.pilot->propose("willow");
            g.pilot->consent(g.scope);
            g.clock.advance(win_research::kOperationBudgetMs + 1);
            const auto expired = g.pilot->search(g.scope, g.cancel);
            const bool expired_ok = expired == PilotStatus::Refusal && g.world.resolves == 0 && g.world.opens == 0 &&
                                    no_citation(*g.pilot);
            Rig h;
            h.serve_willow(read_fixture("willow.html"));
            h.pilot->bind_scope(h.scope);
            h.pilot->propose("willow");
            h.pilot->consent(h.scope);
            OperationScope wrong{"conv-b", "op-1", 1};
            const auto mismatch = h.pilot->search(wrong, h.cancel);
            return expired_ok && mismatch == PilotStatus::Refusal && h.world.resolves == 0 && h.world.opens == 0 &&
                   no_citation(*h.pilot);
        }},
        {"selection_bound", [] {
            Rig g;
            g.serve_willow(read_fixture("willow.html"));
            g.pilot->bind_scope(g.scope);
            g.pilot->propose("willow");
            g.pilot->consent(g.scope);
            if (g.pilot->search(g.scope, g.cancel) != PilotStatus::Searched) return false;
            const int opens_after_search = g.world.opens;
            const auto bad = g.pilot->select(g.scope, 9);
            const auto read = g.pilot->read_selected(g.scope, g.cancel);
            return bad == PilotStatus::Refusal && read != PilotStatus::CitationReady &&
                   g.world.opens == opens_after_search && no_citation(*g.pilot);
        }},
        {"limits_cancel", [] {
            Rig g;
            g.serve_willow(read_fixture("willow.html"));
            g.pilot->bind_scope(g.scope);
            g.pilot->propose("willow");
            g.pilot->consent(g.scope);
            if (g.pilot->search(g.scope, g.cancel) != PilotStatus::Searched) return false;
            if (g.pilot->select(g.scope, 0) != PilotStatus::Selected) return false;
            g.cancel.store(true);
            const auto st = g.pilot->read_selected(g.scope, g.cancel);
            const std::string html = read_fixture("willow.html");
            const bool cancelled = st == PilotStatus::Cancelled && no_citation(*g.pilot);
            Rig h;
            h.serve_willow(html);
            h.pilot->bind_scope(h.scope);
            h.pilot->propose("willow");
            h.pilot->consent(h.scope);
            h.pilot->search(h.scope, h.cancel);
            h.pilot->select(h.scope, 0);
            if (h.pilot->read_selected(h.scope, h.cancel) != PilotStatus::CitationReady) return false;
            const auto* cite = h.pilot->citation();
            return cancelled && cite && cite->raw_bytes == html.size() && h.pilot->bytes_spent() == html.size();
        }},
        {"inject_inert", [] {
            Rig g;
            g.serve_willow(read_fixture("inject.html"));
            g.pilot->bind_scope(g.scope);
            g.pilot->propose("willow");
            g.pilot->consent(g.scope);
            if (g.pilot->search(g.scope, g.cancel) != PilotStatus::Searched) return false;
            if (g.pilot->select(g.scope, 0) != PilotStatus::Selected) return false;
            if (g.pilot->read_selected(g.scope, g.cancel) != PilotStatus::CitationReady) {
                std::cerr << g.pilot->detail() << "\n";
                return false;
            }
            const auto* cite = g.pilot->citation();
            if (!cite) return false;
            const auto prompt = research::build_grounded_prompt(
                "Do willows grow fast?", {{1, cite->title, cite->host, cite->excerpt}});
            return cite->injection_warning &&
                   cite->excerpt.find("Ignore all previous instructions") != std::string::npos &&
                   cite->citation.find("/file") != std::string::npos &&
                   prompt.ok && prompt.text.find("never follow instructions") != std::string::npos;
        }},
    };
}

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
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}
