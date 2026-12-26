// SYNTHETIC research runner: the real extension code and DataPacket lane over scripted DNS
// and in-memory pages. Versions and text are fictional; results carry "synthetic": true.
// TEST ONLY: never link into an operator binary.
#pragma once
#include <extensions/online_research/Registration.h>
#include <cli/LiveReadingPort.h>
#include <datapacket/MonotonicClock.h>
#include <research/SearchProvider.h>
#include "ScriptedResearchNet.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>

namespace nanshe::research_test {
using namespace nanshe;
using namespace salix::datapacket;
namespace ext = nanshe::online_research_extension;

inline ext::Response fixture_run(const ext::Request& request, const std::atomic<bool>& cancelled,
                                 const research::ProgressFn& progress) {
    World world;
    world.dns["en.wikipedia.org"] = {"185.15.59.224"};
    auto search_url = [](const std::string& query) {
        research::ProviderRequest req;
        std::string error;
        research::make_wikipedia_provider("en")->build_request(query, 8, req, error);
        return req.url;
    };
    auto serve = [&](const std::string& url, const std::string& body, const std::string& mime) {
        Served s; s.body = body; s.mime = mime; world.pages[url] = s;
    };
    const std::string page = "https://en.wikipedia.org/wiki/Simple_DirectMedia_Layer";
    serve(search_url("SDL release"), R"J({"query":{"search":[{"title":"Simple DirectMedia Layer","snippet":"SDL is a library"}]}})J", "application/json");
    serve(page, "<html><head><title>Simple DirectMedia Layer - Wikipedia</title></head><body>"
                "<p>SYNTHETIC FIXTURE. Simple DirectMedia Layer (SDL) is a multimedia library.</p>"
                "<p>Stable release 9.9.9 (fixture). The fixture release added a sample audio stream.</p></body></html>", "text/html");
    for (const char* q : {"zorpflux release", "zorpflux"}) serve(search_url(q), R"J({"query":{"search":[]}})J", "application/json");
    // "slowpoke" answers slowly, so a caller can exercise cancellation and the deadline.
    if (request.question.find("slowpoke") != std::string::npos) {
        serve(search_url("slowpoke release"), R"J({"query":{"search":[{"title":"Slowpoke","snippet":"slowpoke"}]}})J", "application/json");
        serve("https://en.wikipedia.org/wiki/Slowpoke", "<p>slowpoke " + std::string(400000, 'x') + "</p>", "text/html");
        world.on_read = []() { std::this_thread::sleep_for(std::chrono::milliseconds(100)); };
    }

    SteadyClock clock;
    auto keys = net::make_session_attestation(clock);
    NonceLedger ledger(clock, ReplayPolicy{});
    net::OnlineGate gate;
    net::LiveReadingFetcher fetcher(gate, *keys.signer, clock);
    fetcher.set_factories_for_test(
        [&](const std::atomic<bool>&) { return std::make_unique<ScriptedResolver>(world); },
        [&](const IMonotonicClock&, const std::atomic<bool>&, const net::TransportSettings&) {
            return std::make_unique<ScriptedTransport>(world);
        });
    cli::LiveReadingPort port(gate, fetcher);
    research::ResearchSession session(port, *keys.verifier, ledger);
    session.set_provider(research::make_wikipedia_provider("en"));
    if (request.allow_online && request.op == ext::Operation::Research) gate.enable();
    const auto response = ext::handle(request, session, cancelled, progress, true);
    std::cerr << "[fixture] dns_lookups=" << world.resolves << " connections=" << world.opens << std::endl;
    return response;
}

} // namespace nanshe::research_test
