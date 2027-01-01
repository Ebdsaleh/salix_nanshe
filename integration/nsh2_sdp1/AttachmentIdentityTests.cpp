#include "AttachmentSession.h"
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include "WinSecurity.h"
#else
#include <cstdlib>
#endif

// T05. Pair the actual AP1 sender and supervising receiver over a private
// duplex channel. The fixture supplies the already-authenticated Session.
// Faults change one field and recompute the SDP1 hash so a test cannot pass
// solely because the outer packet was corrupt.
namespace {
using namespace ap1;
using interop::Frame;
namespace dp = salix::datapacket;
namespace fs = std::filesystem;

void check(bool ok, const std::string &message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct Private {
    fs::path path;
    Private() {
#ifdef _WIN32
        static unsigned serial = 0;
        path =
            fs::temp_directory_path() / ("ap1-t05-" + std::to_string(GetCurrentProcessId()) + "-" +
                                         std::to_string(GetTickCount64()) + "-" + std::to_string(++serial));
        interop::win::Security owner(false);
        check(CreateDirectoryW(path.c_str(), owner.attributes()) != 0, "owner ACL");
#else
        char name[] = "/tmp/ap1-t05-XXXXXX";
        check(mkdtemp(name) != nullptr, "private directory");
        path = name;
#endif
    }
    ~Private() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct Queue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Bytes> messages;
    bool closed = false;
    void send(const Frame &frame) {
        std::lock_guard<std::mutex> g(mutex);
        if (closed)
            throw Error("DISCONNECT");
        messages.push_back(interop::pack(frame.type, frame.request, frame.sequence, frame.payload));
        ready.notify_one();
    }
    Frame read() {
        std::unique_lock<std::mutex> g(mutex);
        if (!ready.wait_for(g, std::chrono::seconds(5), [&] { return closed || !messages.empty(); }))
            throw Error("TIMEOUT");
        if (messages.empty())
            throw Error("DISCONNECT");
        auto f = interop::unpack(messages.front());
        messages.pop_front();
        return f;
    }
    void close() {
        std::lock_guard<std::mutex> g(mutex);
        closed = true;
        ready.notify_one();
    }
};

enum Fault {
    control,
    session,
    conversation,
    pin,
    epoch,
    question,
    oldReceipt,
    badTicket,
    wrongModel,
    oldStage,
    tamper,
    duplicate,
    wrongType,
    replay,
    reusedGrant,
    finalTicket,
    finalInput,
    finalDevice,
    disabled,
    unauthorized
};
void change(Frame &frame, Fault f) {
    if (frame.type == 34 && f == duplicate)
        frame.sequence = 0;
    if (frame.type == 34 && f == wrongType)
        frame.type = interop::Prompt;
    dp::Packet p;
    check(dp::decode_packet(frame.payload, p), "fixture failed to decode");
    if (frame.type == 34 && f == epoch) {
        auto o = decodeOrder(p.payload);
        ++o.binding.epoch[0];
        p.payload = encode(o);
    } else if (frame.type == 36 && f == tamper) {
        auto s = decodeSegment(p.payload);
        s.chunk.at(0) = 'Z';
        p.payload = encode(s);
    } else if (frame.type == 37 && (f == oldReceipt || f == oldStage)) {
        auto a = decodeReceipt(p.payload);
        if (f == oldReceipt && a.receiptSeq == 2)
            a.previous = hash("another receipt");
        if (f == oldStage && a.proof)
            a.proof->stageDigest = hash("earlier call");
        p.payload = encode(a);
    } else
        return;
    p.content_sha256 = hash(p.payload);
    check(dp::encode_packet(p, frame.payload), "fixture failed to encode");
}

U token(std::uint8_t i) {
    U id{};
    id.fill(i);
    return id;
}
constexpr std::uint64_t ticket = 5;
const Model model{hash("test model"), 2048, 128, false};
const Bytes file{'x', 'y', 'z'};
const std::string query = "Summarise A1";

Order order(Fault f) {
    Order o;
    o.binding.message = token(f == reusedGrant ? 7 : 1);
    o.binding.order = token(f == replay ? 9 : 2); // different order, same consumed consent
    if (f == reusedGrant)
        o.binding.order = token(8);
    o.grant = token(3);
    Item i;
    i.id = token(4);
    i.display = "note.txt";
    i.format = "txt";
    i.source = "s1";
    i.declaredSize = i.maxBytes = 3;
    i.expectedHash = hash(file);
    o.items.push_back(i);
    return o;
}

void exercise(const Private &local, const Private &remote, Fault fault, const std::string &expected,
              bool serverRefusal = false) {
    Queue toClient, toCore;
    Peer client{Bytes(48, 0), std::string(32, 'a'), local.path.u8string(), priorPin("new")};
    client.session[0] = 1;
    client.session[32] = 2;
    client.session[40] = 3;
    auto peer = client;
    peer.directory = remote.path.u8string();
    if (fault == session)
        ++peer.session[0];
    if (fault == conversation)
        peer.conversation.back() = 'f';
    if (fault == pin)
        peer.previous = hash("another conversation pin");
    const Channel sender{[&] { return toClient.read(); },
                         [&](Frame f) {
                             change(f, fault);
                             toCore.send(f);
                         },
                         [] { return token(5); },
                         {fault != disabled, fault != unauthorized, {}}};
    const Channel receiver{[&] { return toCore.read(); },
                           [&](Frame f) {
                               change(f, fault);
                               toClient.send(f);
                           },
                           [] { return token(6); },
                           {true, true, {}}};
    std::string coreFailure, clientFailure;
    bool invoked = false, accepted = false;
    Bytes terminal(80);
    terminal[0] = terminal[1] = terminal[2] = terminal[3] = 1;
    terminal[4] = 67;
    terminal[8] = terminal[12] = terminal[16] = terminal[24] = 1;
    terminal[40] = static_cast<unsigned char>(ticket);
    Order bound;
    auto work = [&] {
        try {
            Exchange core(receiver, peer, true);
            core.receive();
            const auto frame = toCore.read();
            check(frame.type == interop::Prompt && frame.request == 2 && frame.sequence == 0,
                  "prompt envelope");
            core.prompt(interop::text(frame.payload, core.order().binding.correlation, interop::maxPrompt));
            core.beforeModel();
            invoked = true;
            check(core.stage().text == "Q 12\nSummarise A1\nA1 3\nxyz\n", "stage");
            const auto &plan = core.stage();
            Proof proof;
            proof.modelDigest = model.digest;
            proof.stageDigest = stageDigest(plan);
            proof.coverageMapDigest = plan.coverage;
            proof.formattedTokens = proof.evaluatedTokens = 67;
            proof.effectiveOutput = 128;
            core.evaluated(proof, model, false); // deliberate call-counter double, no inference claim
            core.deliver(ticket, true, false);
            if (fault == control) {
                core.output(terminal);
                core.ack();
                core.finish(true);
            }
        } catch (const Error &e) {
            coreFailure = e.reason;
        } catch (const std::exception &e) {
            coreFailure = e.what();
        }
        toClient.close();
    };
    std::thread worker(work);
    try {
        Exchange clientSide(sender, client, false);
        const Origin origin{hash(file), true, true, true, false, false, hash("picker")};
        clientSide.beginSend(order(fault), {file}, {origin}, query);
        toCore.send({interop::Prompt, 2, 0,
                     interop::packet(clientSide.order().binding.correlation,
                                     fault == question ? "Summarise B1" : query)});
        auto expectedModel = model;
        if (fault == wrongModel)
            expectedModel.digest = hash("other model");
        clientSide.verifyAnswer(fault == badTicket ? ticket + 1 : ticket, expectedModel);
        if (clientSide.evidence()) {
            bound = clientSide.order();
            auto wireFinal = terminal;
            if (fault == finalTicket)
                wireFinal[40]++;
            if (fault == finalInput)
                wireFinal[4]++;
            if (fault == finalDevice)
                wireFinal[3]++;
            clientSide.output(wireFinal);
            clientSide.ack();
            clientSide.finish(true);
            accepted = true;
        }
    } catch (const Error &e) {
        clientFailure = e.reason;
    } catch (const std::exception &e) {
        clientFailure = e.what();
    }
    toCore.close();
    worker.join();
    const auto diagnostic =
        "case " + std::to_string(fault) + " client=" + clientFailure + " core=" + coreFailure;
    check(accepted == (fault == control), diagnostic);
    if (fault == control) {
        check(clientFailure.empty() && coreFailure.empty() && invoked, diagnostic);
        auto digest = hash(encode(bound));
        for (std::uint8_t actor = 0; actor < 2; ++actor) {
            const auto &dir = actor ? peer.directory : client.directory;
            const auto r = Journal::recover(dir, bound.binding, digest, actor);
            check(r && r->phase == 5 && r->rows.at(0).outcome == 1, "terminal identity");
            auto stale = bound.binding;
            ++stale.message[0];
            check(!Journal::recover(dir, stale, digest, actor), "stale readback");
        }
    } else {
        check((serverRefusal ? coreFailure : clientFailure) == expected, diagnostic);
        check(invoked == (fault == badTicket || fault == wrongModel || fault == oldStage ||
                          fault == finalTicket || fault == finalInput || fault == finalDevice),
              diagnostic);
    }
}
} // namespace

int main() try {
    Private local, remote;
    exercise(local, remote, control, "");
    exercise(local, remote, replay, "REPLAY");
    exercise(local, remote, reusedGrant, "REPLAY");
    exercise(Private{}, Private{}, finalTicket, "BINDING");
    exercise(Private{}, Private{}, finalInput, "EVALUATION");
    exercise(Private{}, Private{}, finalDevice, "EVALUATION");
    for (const auto f : {session, conversation, pin, epoch, question})
        exercise(Private{}, Private{}, f, "BINDING", true);
    for (const auto f : {badTicket, oldReceipt, wrongModel, oldStage})
        exercise(Private{}, Private{}, f, "BINDING");
    exercise(Private{}, Private{}, tamper, "HASH", true);
    exercise(Private{}, Private{}, duplicate, "SEQUENCE", true);
    exercise(Private{}, Private{}, wrongType, "SEQUENCE", true);
    exercise(Private{}, Private{}, disabled, "POLICY");
    exercise(Private{}, Private{}, unauthorized, "UNAUTHORIZED");
    std::cout << "T05 PASS paired AP1 control, durable identities, 19 refusal cases\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << "T05 failure " << e.what() << '\n';
    return 1;
}
