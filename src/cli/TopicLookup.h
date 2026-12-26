#pragma once
// M01 bridge for the existing chat-tools `/web TOPIC` command: one explicit,
// operator-initiated Wikipedia search plus a read of the top result, both through the
// Salix DataPacket reading lane (DPM1 -> attested fetch -> DPR1 -> SDP1 PassiveText),
// formatted as the same bounded "LIVE WEB SOURCE" evidence block chat-tools already
// grounds on (<= 700 bytes). The network gate is opened only for the duration of that
// explicit command. Portable; used by chat-tools when built with NANSHE_ENABLE_NET.
#include <net/LiveFetcher.h>
#include <atomic>
#include <memory>
#include <string>
namespace nanshe::cli {
struct TopicEvidence {
    int status = 2;              // 0 ok; nonzero = refused/failed (no model call)
    std::string source_text;     // bounded, sanitised, UNTRUSTED data
    std::string failure;         // category/detail when status != 0 (no secrets)
};
class TopicLookup {
public:
    TopicLookup();
    ~TopicLookup();
    TopicLookup(const TopicLookup&) = delete;
    TopicLookup& operator=(const TopicLookup&) = delete;
    TopicEvidence lookup(const std::string& topic, const std::atomic<bool>& cancelled);
    void set_factories_for_test(nanshe::net::LiveReadingFetcher::ResolverFactory resolver,
                                nanshe::net::LiveReadingFetcher::TransportFactory transport);
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nanshe::cli
