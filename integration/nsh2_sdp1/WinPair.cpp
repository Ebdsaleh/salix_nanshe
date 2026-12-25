#include "WinVcccPort.h"
#include <iostream>
#include <map>

namespace {
namespace client = vccc_windows::nsh2;
using namespace interop::win;
using interop::Bytes;

// Test-only controller journal backing. Reopen the real VCCC Journal over these
// same bytes for every process. All Nanshe snapshots use the real Windows store.
struct Memory final : vccc::IPrivateFolder {
    std::map<std::string, Bytes> entries;
    bool ok(std::string &) const override { return true; }
    std::string identity() const override { return "memory"; }
    bool list(std::vector<std::string> &names, size_t limit, std::string &) override {
        if (entries.size() > limit)
            return false;
        for (auto &p : entries)
            names.push_back(p.first);
        return true;
    }
    std::unique_ptr<vccc::IPrivateFolder> open_folder(const std::string &, std::string &) override {
        return {};
    }
    vccc::EntryProbe probe(const std::string &name, uint64_t limit) override {
        if (!exists(name) || entries.at(name).size() > limit)
            return {"invalid", 0};
        return {"", entries.at(name).size()};
    }
    std::string read(const std::string &name, uint64_t limit, Bytes &b) override {
        auto r = probe(name, limit);
        if (r.problem.empty())
            b = entries.at(name);
        return r.problem;
    }
    std::string publish(const std::string &name, const Bytes &b) override {
        return entries.emplace(name, b).second ? "" : "duplicate";
    }
    bool exists(const std::string &name) override { return entries.count(name) != 0; }
};
void pair(const std::wstring &exe) {
    Memory memory;
    using client::Outcome;
    using client::Research;
    const std::string key = client::conversation_key("session-1");
    const std::string page = "https://en.wikipedia.org/wiki/Willow";
    auto run = [&](const std::string &q, Outcome expected, Research mode = Research::Offline,
                   bool web = false, std::string url = "", bool other = false) {
        Options o;
        o.executable = exe;
        o.key = other ? client::conversation_key("session-2") : key;
        o.route = mode == Research::Offline ? "chat" : mode == Research::Fetch ? "page" : "search-open-first";
        if (web)
            o.network = "scripted";
        client::Journal journal(memory, o.key, true);
        client::View before, after;
        NSH_LOCAL_CHECK(journal.load(before));
        o.pin = before.pin;
        VcccPort port(o);
        client::Status status;
        if (q == "slow")
            status.clicked = client::clock_ms();
        auto r = client::exchange(port, journal, {q, mode, url, true}, o.pin, status);
        std::cout << "VCCC " << o.route << " " << r.stage << " outcome=" << static_cast<int>(r.outcome)
                  << " committed=" << r.committed << std::endl;
        NSH_LOCAL_CHECK(r.settled && r.acknowledged && !r.violation && r.outcome == expected &&
                        journal.load(after) && !after.uncertain && after.last == expected);
        if (expected == Outcome::Completed) {
            NSH_LOCAL_CHECK(r.committed && after.pin != before.pin &&
                            after.chat.messages.size() == before.chat.messages.size() + 2);
            if (web)
                NSH_LOCAL_CHECK(after.citations.size() == before.citations.size() + 1 &&
                                after.citations.back().url == page &&
                                after.citations.back().text == "warning" &&
                                after.chat.messages.back().text == "White willow is Salix alba [1].");
        } else
            NSH_LOCAL_CHECK(!r.committed && before.snapshot == after.snapshot);
        return after;
    };
    run("remember 732", Outcome::Completed);
    NSH_LOCAL_CHECK(run("recall", Outcome::Completed)
                        .chat.messages.back()
                        .text.find("Prior assistant: Fixture: remember 732") != std::string::npos);
    NSH_LOCAL_CHECK(run("recall", Outcome::Completed, Research::Offline, false, "", true)
                        .chat.messages.back()
                        .text.find("732") == std::string::npos);
    run("slow", Outcome::Cancelled);
    run("fail", Outcome::Failed);
    run("willow", Outcome::Refused, Research::Search);
#ifdef PACKET_NET
    run("willow", Outcome::Completed, Research::Search, true);
    run("willow", Outcome::Completed, Research::Fetch, true, page);
    run("willow", Outcome::Refused, Research::Fetch, true, page + "BadTLS");
    run("willow", Outcome::Refused, Research::Fetch, true, page + "BadPeer");
    auto view = run("fifth", Outcome::Completed);
    NSH_LOCAL_CHECK(view.omitted == 1 && view.context.size() == 4);
#endif
}
} // namespace
int wmain(int argc, wchar_t **argv) {
    try {
        NSH_LOCAL_CHECK(argc == 2);
        pair(argv[1]);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "VCCC Windows exchange failed " << e.what() << "\n";
        return 2;
    }
}
