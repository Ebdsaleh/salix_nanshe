#include "WinVcccPort.h"
#include <filesystem>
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
// Test only. Faults cross the actual Port/Client boundary, one per real
// process. The production port has no injection switches.
enum class Fault { Body, MissingEnd, ReceiptSequence, Snapshot };
struct Interrupted final : client::Port {
    VcccPort port;
    const Fault fault;
    bool injected = false;
    Interrupted(const Options &o, Fault f) : port(o), fault(f) {}
    unsigned authenticated_pid() override { return port.authenticated_pid(); }
    bool send(const Bytes &b, interop::Id deadline) override {
        auto f = interop::unpack(b);
        if (fault == Fault::ReceiptSequence && f.type == interop::Ack) {
            injected = true;
            return port.send(interop::pack(f.type, f.request, f.sequence + 1, f.payload), deadline);
        }
        return port.send(b, deadline);
    }
    client::Read receive(Bytes &b, interop::Id deadline) override {
        auto result = port.receive(b, deadline);
        if (fault == Fault::Body && result == client::Read::Data &&
            interop::unpack(b).type == interop::Body) {
            b.back() ^= 1;
            injected = true;
        }
        if (fault == Fault::MissingEnd && result == client::Read::ServerEnd) {
            injected = true;
            return client::Read::Error;
        }
        return result;
    }
    bool finish_writes(interop::Id deadline) override { return port.finish_writes(deadline); }
    bool retire(Bytes &b, interop::Id deadline) override {
        if (!port.retire(b, deadline))
            return false;
        if (fault == Fault::Snapshot && !b.empty()) {
            b.back() ^= 1;
            injected = true;
        }
        return true;
    }
};
void interrupted(const std::wstring &exe) {
    for (Fault fault : {Fault::Body, Fault::MissingEnd, Fault::ReceiptSequence, Fault::Snapshot}) {
        Options o;
        o.executable = exe;
        o.key = client::conversation_key("uncertain");
        Memory memory;
        client::Journal journal(memory, o.key, true);
        client::Status status;
        Interrupted port(o, fault);
        auto r = client::exchange(port, journal, {"unconfirmed", client::Research::Offline, "", true}, o.pin,
                                  status);
        const char *expected = fault == Fault::Body              ? "receive"
                               : fault == Fault::MissingEnd      ? "server end"
                               : fault == Fault::ReceiptSequence ? "receipt"
                                                                 : "retire and verify private snapshot";
        client::View after;
        client::Journal reopened(memory, o.key, true);
        NSH_LOCAL_CHECK(port.injected && !status.can_stop && !r.settled && !r.committed &&
                        r.stage == expected && r.acknowledged == (fault == Fault::Snapshot) &&
                        reopened.load(after) && after.uncertain && after.chat.messages.empty() &&
                        after.snapshot.empty() && after.context.empty());
        if (fault != Fault::Body)
            NSH_LOCAL_CHECK(r.outcome == client::Outcome::Completed && r.final.size() == 80);
        std::cout << "PASS VCCC uncertain at " << expected << ", no history promoted" << std::endl;
    }
}

// Feed actual untrained GGUF through the real non-fixture VCCC journal and
// exchange code. The controller reopens its journal before every new child.
void modelPair(const std::wstring &exe, const std::wstring &granite, const std::wstring &qwen) {
    for (bool useQwen : {false, true}) {
        Memory memory;
        Options o;
        o.executable = exe;
        o.model = useQwen ? qwen : granite;
        o.policy.qwen = useQwen;
        o.policy.ramMiB = 65;
        o.policy.threads = 1;
        o.supervised = true;
        o.key = client::conversation_key(useQwen ? "model-q" : "model-g");
        for (unsigned i = 0; i < 3; ++i) {
            client::Journal journal(memory, o.key, false);
            client::View before, after;
            NSH_LOCAL_CHECK(journal.load(before) && !before.uncertain &&
                            before.context.size() == (i ? 1u : 0u));
            o.pin = before.pin;
            o.policy.tokens = i == 1 ? 1 : 8;
            VcccPort port(o);
            client::Status status;
            auto r = client::exchange(port, journal,
                                      {i ? "continue" : "hello", client::Research::Offline, "", true}, o.pin,
                                      status);
            if (!r.settled)
                std::cerr << "model exchange failed at " << r.stage << " " << port.failure() << std::endl;
            NSH_LOCAL_CHECK(r.settled && r.acknowledged && !r.violation && r.final.size() == 80 &&
                            r.final[3] == 1 && journal.load(after) && !after.uncertain);
            if (i == 1) {
                NSH_LOCAL_CHECK(!r.committed && r.outcome == client::Outcome::Partial &&
                                after.snapshot == before.snapshot && after.pin == before.pin);
            } else {
                NSH_LOCAL_CHECK(r.committed && r.outcome == client::Outcome::Completed &&
                                after.pin != before.pin &&
                                after.context.size() == before.context.size() + 1 &&
                                after.chat.messages.back().text == "Z");
            }
            std::cout << "PASS model VCCC " << (useQwen ? "qwen4" : "granite") << " step=" << i + 1
                      << " committed=" << r.committed << std::endl;
        }
    }
}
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
        if (!r.settled && !port.failure().empty())
            std::cerr << port.failure() << std::endl;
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
    interrupted(exe);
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
#ifdef B03_PROCESS_TEST
int main(int argc, char **argv) {
#else
int wmain(int argc, wchar_t **argv) {
#endif
    try {
        if (argc == 5 && std::filesystem::path(argv[2]) == "startup") {
            modelPair(std::filesystem::path(argv[1]).wstring(), std::filesystem::path(argv[3]).wstring(),
                      std::filesystem::path(argv[4]).wstring());
            return 0;
        }
        NSH_LOCAL_CHECK(argc == 2);
        pair(std::filesystem::path(argv[1]).wstring());
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "VCCC Windows exchange failed " << e.what() << "\n";
        return 2;
    }
}
