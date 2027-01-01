// Linux-only AP1 duplex test. Uses ephemeral fixture keys and simulated
// scanner and generation results, never production clearance or inference.
#include "AttachmentSession.h"
#include <datapacket/procurement/Scanner.h>
#include <datapacket/procurement/ScanTestKey.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <thread>
#include <sys/socket.h>
#include <unistd.h>

namespace {
using namespace ap1;
using interop::Frame;

void check(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

constexpr auto clean = ScanVerdict::Clean;
struct Attempt {
    ScanRequest request;
    ScanClaim claim;
};
struct Actor {
    std::uint8_t role;
    ScanVerdict middle;
    bool required;
    std::atomic<bool>* stop = nullptr;
    ScanTestKey key{};
    std::vector<Attempt> attempts{};
    std::string failure{};
    std::string provider() const { return role ? "fixture.core" : "fixture.picker"; }
};
thread_local Actor* active = nullptr;

class Job final : public ScanJob {
    ScanClaim claim;
public:
    explicit Job(ScanClaim c) : claim(std::move(c)) {}
    std::optional<ScanClaim> poll() override {
        if (active->stop && active->role && active->attempts.size() == 2) {
            active->stop->store(true);
            return std::nullopt;
        }
        return claim;
    }
};
std::unique_ptr<ScanJob> start(ScanRequest q, std::shared_ptr<const Bytes> snapshot, Deadline deadline) {
    auto& a = *active;
    check(q.actor == a.role && std::chrono::steady_clock::now() < deadline, "wrong actor or clock");
    ScanClaim c;
    c.provider = a.provider();
    c.engine = "engine-3";
    c.signatures = "definitions-42";
    c.started = c.completed = c.definitions = q.issued;
    c.requestHash = hash(scanRequestBytes(q));
    c.bytes = snapshot->size();
    c.target = hash(*snapshot);
    c.verdict = a.attempts.size() == 1 ? a.middle : clean;
    c.signature = a.key.sign(scanSigningBytes(c));
    a.attempts.push_back({q, c});
    return std::make_unique<Job>(c);
}
} // namespace

namespace ap1 {
ScanTrust installedScanTrust() {
    if (!active) return {};
    return {active->provider(), active->key.publicKey(), start};
}
} // namespace ap1

namespace {
U id(std::uint8_t n) { return U{n}; }
const std::string question = "Compare sources";
const Snapshots files{{'a'}, {'b', 'b'}, {'c', 'c', 'c'}};
const Model model{hash("fixture model"), 2048, 128, false};
constexpr std::uint64_t ticket = 12;

struct Side {
    int fd;
    Actor& actor;
    Peer peer{};
    unsigned segments = 0, orders = 0, prompts = 0;
    Side(int socket, Actor& side) : fd(socket), actor(side) {
        timeval limit{5, 0};
        for (int opt : {SO_SNDTIMEO, SO_RCVTIMEO})
            check(!setsockopt(fd, SOL_SOCKET, opt, &limit, sizeof(limit)), "timeout");
        char name[] = "/tmp/ap1-scan-XXXXXX";
        check(mkdtemp(name), "private root");
        peer.directory = name;
        peer.previous = priorPin("new");
        peer.conversation = std::string(32, 'd');
        peer.session = Bytes(48);
        peer.session[0] = 1;
        peer.session[32] = 2;
        peer.session[40] = 3;
    }
    ~Side() {
        close(fd);
        std::error_code ec;
        std::filesystem::remove_all(peer.directory, ec);
    }
    Frame read() const {
        Bytes bytes(24 + 32768);
        const auto n = recv(fd, bytes.data(), bytes.size(), MSG_TRUNC);
        if (n <= 0) throw Error(n < 0 ? "TIMEOUT" : "DISCONNECT");
        check(static_cast<std::size_t>(n) <= bytes.size(), "oversize");
        bytes.resize(static_cast<std::size_t>(n));
        return interop::unpack(bytes);
    }
    void write(const Frame& f) {
        const auto bytes = interop::pack(f.type, f.request, f.sequence, f.payload);
        if (send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(bytes.size()))
            throw Error("DISCONNECT");
        segments += f.type == 36;
        orders += f.type == 34;
        prompts += f.type == interop::Prompt;
    }
    template<class F> void run(F body) {
        active = &actor;
        try {
            unsigned frames = 0;
            Channel channel{[&]{
                // Selection and two report/receipt pairs precede scan completion.
                if (actor.stop && !actor.role && ++frames == 6) {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                    while (!actor.stop->load() && std::chrono::steady_clock::now() < until)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    check(actor.stop->load(), "receiver never polled the pending job");
                    throw Error("CANCEL");
                }
                return read();
            }, [&](const Frame& f){ write(f); },
                            [&]{ return id(actor.role ? 91 : 90); }, {true, true, {}, actor.required}};
            channel.controlPending = [&]{
                char byte;
                return recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) > 0;
            };
            Exchange exchange(channel, peer, actor.role != 0);
            body(exchange);
        } catch (const std::exception& e) {
            actor.failure = e.what();
        }
        active = nullptr;
        shutdown(fd, SHUT_WR);
    }
};

Report reopen(const Side& s, const Order& bound, std::size_t count) {
    const auto& a = s.actor;
    check(a.attempts.size() == count, "unexpected provider count");
    auto manifest = hash(encode(bound));
    Journal::maintain(s.peer.directory);
    auto r = Journal::recover(s.peer.directory, bound.binding, manifest, a.role);
    check(r && r->phase == 5 && r->issuer == a.role && r->rows.size() == files.size(), "terminal pin");
    for (std::size_t i = 0; i < files.size(); ++i) {
        auto item = bound.items.at(i).id;
        check(r->rows[i].policy == scanPolicy && r->rows[i].id == item &&
              r->rows[i].decision != 1, "policy downgrade");
        auto bytes = Journal::scanRecord(s.peer.directory, bound.binding, manifest, a.role, item);
        if (i >= count) {
            check(!bytes, "unobserved scan record");
            continue;
        }
        const auto& attempt = a.attempts[i];
        const auto& q = attempt.request;
        check(q.manifest == manifest && q.actor == a.role && q.item == item &&
              q.target == hash(files[i]) && q.bytes == files[i].size(), "scan request binding");
        auto key = a.key.publicKey();
        auto signing = scanSigningBytes(attempt.claim);
        check(verifyScanSignature(key, signing, attempt.claim.signature), "provider signature");
        Bytes prefix{'S','E','V','1'};
        auto append = [&](const auto& b){ prefix.insert(prefix.end(), b.begin(), b.end()); };
        append(scanRequestBytes(q));
        if (a.stop && a.role && i == 1) {
            check(bytes && bytes->size() == prefix.size() + 8 + 1 + 6 &&
                  std::equal(prefix.begin(), prefix.end(), bytes->begin()) &&
                  std::string(bytes->end() - 6, bytes->end()) == "CANCEL", "no invented scanner response");
            continue;
        }
        append(hash(Bytes(key.begin(), key.end())));
        append(signing);
        append(attempt.claim.signature);
        check(bytes && bytes->size() > prefix.size() &&
              std::equal(prefix.begin(), prefix.end(), bytes->begin()), "JEV1 signed evidence");
    }
    return *r;
}

void exercise(ScanVerdict picker, ScanVerdict resident, const std::string& expected,
              bool senderScan = true, bool receiverScan = true, bool interrupt = false) {
    Actor sender{0, picker, senderScan}, receiver{1, resident, receiverScan};
    std::atomic<bool> stop{false};
    if (interrupt) sender.stop = receiver.stop = &stop;
    int pair[2];
    check(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair), "socketpair");
    Side left(pair[0], sender), right(pair[1], receiver);
    Order order, bound;
    if (senderScan) order.policy = scanPolicy;
    order.binding.message = id(1);
    order.binding.order = id(2);
    order.grant = id(3);
    std::vector<Origin> origins;
    for (const auto& file : files) {
        Item item;
        item.id = id(static_cast<std::uint8_t>(4 + file.size()));
        item.source = "s" + std::to_string(file.size());
        item.display = item.source + ".txt";
        item.format = "txt";
        item.declaredSize = item.maxBytes = static_cast<std::uint32_t>(file.size());
        item.expectedHash = hash(file);
        order.items.push_back(item);
        origins.push_back({*item.expectedHash, true, true, true, false, false, hash(item.source)});
    }
    bool invoked = false, committed = false;
    std::thread worker([&]{
        right.run([&](Exchange& x){
            x.receive();
            auto message = right.read();
            check(message.type == interop::Prompt && message.request == 2 && !message.sequence, "prompt");
            x.prompt(interop::text(message.payload, x.order().binding.correlation, interop::maxPrompt));
            x.beforeModel();
            invoked = true;
            const auto& stage = x.stage();
            check(stage.text == "Q 15\nCompare sources\nA1 1\na\nA2 2\nbb\nA3 3\nccc\n", "full snapshot");
            Proof p;
            p.modelDigest = model.digest;
            p.stageDigest = stageDigest(stage);
            p.coverageMapDigest = stage.coverage;
            p.formattedTokens = p.evaluatedTokens = 67;
            p.effectiveOutput = model.ceiling;
            x.evaluated(p, model, false);
            x.deliver(ticket, true, false);
            Bytes terminal(80);
            terminal[0] = terminal[1] = terminal[2] = terminal[3] = 1;
            terminal[4] = 67;
            terminal[8] = terminal[12] = terminal[16] = terminal[24] = 1;
            terminal[40] = static_cast<std::uint8_t>(ticket);
            x.output(terminal);
            right.write({interop::Final, 2, 1, terminal});
            auto ack = right.read();
            check(ack.type == interop::Ack && ack.request == 2 && ack.sequence == 1, "ACK");
            x.ack();
            x.finish(true);
            committed = true;
        });
    });
    left.run([&](Exchange& x){
        try { x.beginSend(order, files, origins, question); }
        catch (...) { bound = x.order(); throw; }
        bound = x.order();
        left.write({interop::Prompt, 2, 0, interop::packet(bound.binding.correlation, question)});
        x.verifyAnswer(ticket, model);
        const auto result = left.read();
        check(x.evidence() && result.type == interop::Final, "inclusion proof");
        x.output(result.payload);
        left.write({interop::Ack, 2, 1, {}});
        x.ack();
        x.finish(true);
    });
    worker.join();
    const std::string log = "expected " + expected + " sender=" + sender.failure + " core=" + receiver.failure;
    check(invoked == expected.empty() && committed == expected.empty() &&
          left.prompts == unsigned(expected.empty()), log);
    if (senderScan != receiverScan) {
        check(!left.orders && !left.segments && sender.attempts.empty() && receiver.attempts.empty() &&
              receiver.failure == "POLICY" && sender.failure == "DISCONNECT", log);
        return;
    }
    check(sender.failure == expected, log);
    const bool senderDenied = picker != clean;
    check(receiver.failure == (senderDenied ? "DISCONNECT" : expected), log);
    check(left.orders == unsigned(!senderDenied) && left.segments == (senderDenied ? 0u : 3u), "cargo count");
    auto report = reopen(left, bound, senderDenied ? 2 : 3);
    if (interrupt) {
        const auto peer = reopen(right, bound, 2);
        check(stop && peer.rows[1].verdict == 4 && !peer.rows[1].malware_clearance &&
              !peer.rows[2].verdict && peer.rows.front().malware_clearance, "abort during receiver scan");
        for (const auto* result : {&peer, static_cast<const Report*>(&report)})
            for (const auto& row : result->rows)
                check(row.outcome == 6 && row.reason == "CANCEL" && !row.includedBytes &&
                      !row.transport, "cancelled report");
        return;
    }
    if (senderDenied) {
        check(receiver.attempts.empty(), "receiver started before sender approval");
    } else {
        const auto peer = reopen(right, bound, resident == clean ? 3 : 2);
        for (std::size_t i=0; i<3; ++i) {
            const auto& row = report.rows[i];
            const auto& other = peer.rows[i];
            check(row.id == other.id && row.verdict == other.verdict && row.decision == other.decision &&
                  row.reason == other.reason && row.outcome == other.outcome, "receipt and peer disagree");
        }
        check(sender.attempts[0].request.challenge != receiver.attempts[0].request.challenge,
              "independent actor challenges");
    }
    if (expected.empty()) {
        for (const auto& row : report.rows)
            check(row.outcome == 1 && row.includedBytes == row.bytes && row.transport == 2 &&
                  row.verdict == 1 && row.scanner_executed && row.malware_clearance &&
                  row.scanner == receiver.provider() && row.decision == 2, "clean inclusion");
    } else {
        const auto& rejected = report.rows[1];
        check(rejected.reason == expected && !rejected.malware_clearance &&
              rejected.decision == (expected == "MALWARE" ? 3 : 4), "refusal accounting " + log);
        for (const auto& row : report.rows) check(!row.includedBytes && !row.transport, "false delivery");
        const auto& first = report.rows[0];
        const auto& last = report.rows[2];
        const bool stop = expected == "CANCEL";
        check(first.verdict == 1 && first.malware_clearance == 1 && first.decision == 2 &&
              first.outcome == (stop ? 6 : 7) && first.reason == (stop ? "CANCEL" : "SET_INCOMPLETE"),
              "prior verified peer " + log);
        check(!last.verdict && !last.scanner_executed && !last.malware_clearance &&
              last.outcome == (stop ? 6 : 7) && last.reason == (stop ? "CANCEL" : "NOT_ATTEMPTED"),
              "untouched peer " + log);
    }
}
} // namespace

int main() try {
    exercise(clean, clean, "");
    exercise(ScanVerdict::Malicious, clean, "MALWARE");
    exercise(clean, ScanVerdict::Malicious, "MALWARE");
    exercise(clean, ScanVerdict::Suspicious, "SCAN_ERROR");
    exercise(clean, ScanVerdict::Unavailable, "SCAN_UNAVAILABLE");
    exercise(clean, ScanVerdict::Error, "SCAN_ERROR");
    exercise(clean, ScanVerdict::Timeout, "TIMEOUT");
    exercise(clean, ScanVerdict::Cancelled, "CANCEL");
    exercise(clean, clean, "CANCEL", true, true, true);
    exercise(clean, clean, "POLICY", true, false);
    exercise(clean, clean, "POLICY", false, true);
    std::cout << "AP1 scanner duplex PASS 11 cases, 3 snapshots, independent signed fixtures, verified "
                 "custody and no fallback. Simulated inference and verdicts only.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "AP1 scanner duplex failed: " << e.what() << '\n';
    return 1;
}
