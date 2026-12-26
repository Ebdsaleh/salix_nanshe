// Live "online_research" runner: verified DNS/TLS through the DataPacket reading lane.
// No listener, no model, no file access beyond the optional Brave key file.
#include <extensions/online_research/Registration.h>
#include <cli/LiveReadingPort.h>
#include <datapacket/MonotonicClock.h>
#include <net/LiveFetcher.h>
#include <research/SearchProvider.h>
namespace nanshe::online_research_extension {

Runner live_runner() {
    return [](const Request& request, const std::atomic<bool>& cancelled, const research::ProgressFn& progress) {
        salix::datapacket::SteadyClock clock;
        auto keys = nanshe::net::make_session_attestation(clock);
        if (!keys.valid()) return invalid_request("OS random source unavailable");
        salix::datapacket::NonceLedger ledger(clock, salix::datapacket::ReplayPolicy{});
        nanshe::net::OnlineGate gate;                   // closed unless this invocation opens it
        nanshe::net::LiveReadingFetcher fetcher(gate, *keys.signer, clock, nanshe::net::LiveFetchSettings{});
        nanshe::cli::LiveReadingPort port(gate, fetcher);
        research::ResearchSession session(port, *keys.verifier, ledger);
        if (request.provider == "brave") {
            std::string source;
            std::string key = research::load_brave_api_key(source);
            session.set_provider(research::make_brave_provider(key));
            for (char& c : key) c = '\0';
        } else {
            session.set_provider(research::make_wikipedia_provider(request.lang));
        }
        if (request.allow_online && request.op == Operation::Research) gate.enable();
        return handle(request, session, cancelled, progress, false);
    };
}
} // namespace nanshe::online_research_extension
