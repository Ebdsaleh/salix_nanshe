// Single-use, controller-launched interoperability endpoint. No public
// listener.
#include "Turn.h"
#include "ResidentIdle.h"
#ifdef NANSHE_DEV_LOCAL_TEXT
#include <datapacket/procurement/Scanner.h>
#endif
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <algorithm>
#include <core/GenerationTurn.h>
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include "WinLocal.h"
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace interop {
using namespace std::chrono_literals;
namespace {
Id now() { return core::SteadyMonoClock{}.now_ms(); }
void check(Id limit) { require(p1::deadline_open(now(), limit)); }
#ifdef _WIN32
using win::Link;
using win::random16;
unsigned selfPid() { return GetCurrentProcessId(); }
#else
unsigned selfPid() { return getpid(); }
Bytes random16() {
    Bytes b(16);
    require(getrandom(b.data(), 16, 0) == 16 && b != Bytes(16));
    return b;
}
class Link {
    pid_t parent = getppid();
    Fd process{static_cast<int>(syscall(SYS_pidfd_open, parent, 0))};
    Fd socketFd{STDIN_FILENO};
    void alive() const {
        pollfd p{process.value, POLLIN, 0};
        require(parent > 1 && getppid() == parent && process.value >= 0 && poll(&p, 1, 0) == 0);
    }

  public:
    explicit Link(int fd = STDIN_FILENO) : socketFd(fd) {
        alive();
        int type = 0;
        socklen_t len = sizeof(type);
        require(!getsockopt(socketFd.value, SOL_SOCKET, SO_TYPE, &type, &len) && type == SOCK_SEQPACKET);
        sockaddr_un address{};
        len = sizeof(address);
        require(!getpeername(socketFd.value, reinterpret_cast<sockaddr *>(&address), &len) &&
                address.sun_family == AF_UNIX && len == offsetof(sockaddr_un, sun_path));
        int one = 1;
        require(!setsockopt(socketFd.value, SOL_SOCKET, SO_PASSCRED, &one, sizeof(one)) &&
                !fcntl(socketFd.value, F_SETFL, O_NONBLOCK) && !fcntl(socketFd.value, F_SETFD, FD_CLOEXEC));
        ucred peer{};
        socklen_t size = sizeof(peer);
        require(!getsockopt(socketFd.value, SOL_SOCKET, SO_PEERCRED, &peer, &size) && size == sizeof(peer) &&
                peer.pid == parent && peer.uid == getuid() && peer.gid == getgid() && getuid() == geteuid() &&
                getgid() == getegid());
        alive();
    }
    void bootstrap() const {
        alive();
        // On a socketpair SO_PEERCRED identifies the creator at both ends. Prove
        // the child to the launcher via the kernel credentials on a bootstrap
        // record.
        require(send(socketFd.value, "", 1, MSG_NOSIGNAL) == 1);
    }
    bool ready(int timeout) const {
        alive();
        pollfd p{socketFd.value, POLLIN, 0};
        int n = poll(&p, 1, timeout);
        require(n >= 0);
        return n != 0;
    }
    void write(unsigned type, Id id, unsigned sequence, const Bytes &payload, Id limit) const {
        auto b = pack(type, id, sequence, payload);
        limit = std::min(limit, now() + 5000);
        for (;;) {
            check(limit);
            alive();
            auto n = send(socketFd.value, b.data(), b.size(), MSG_NOSIGNAL);
            if (n == static_cast<ssize_t>(b.size())) {
                check(limit);
                return;
            }
            require(n < 0 && errno == EAGAIN);
            pollfd p{socketFd.value, POLLOUT, 0};
            require(poll(&p, 1, 5) >= 0);
        }
    }
    Bytes record(Id limit, bool end = false, bool context = false, bool extension = false) const {
        while (!ready(5))
            check(limit);
        check(limit);
        Bytes b(extension ? 24 + 32768 : context ? 24 + 72 * 1024 + 88 : 24 + textOverhead + maxPrompt);
        iovec io{b.data(), b.size()};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(ucred))]{};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        auto n = recvmsg(socketFd.value, &msg, MSG_CMSG_CLOEXEC);
        check(limit);
        alive();
        require(n >= 0 && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)));
        auto *c = CMSG_FIRSTHDR(&msg);
        if (end) {
            // A zero-length record still carries credentials. Only directional EOF is
            // End.
            require(!n && !c);
            return {};
        }
        require(n > 0 && c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_CREDENTIALS &&
                c->cmsg_len == CMSG_LEN(sizeof(ucred)) && !CMSG_NXTHDR(&msg, c));
        ucred cred{};
        std::memcpy(&cred, CMSG_DATA(c), sizeof(cred));
        require(cred.pid == parent && cred.uid == getuid() && cred.gid == getgid());
        b.resize(static_cast<std::size_t>(n));
        return b;
    }
    Frame read(Id limit, bool end = false, bool context = false) const {
        auto b = record(limit, end, context);
        return end ? Frame{} : unpack(b);
    }
    void notify(const Bytes &data, bool optional = false) const {
        const auto until = now() + 5000;
        for (;;) {
            auto n = send(socketFd.value, data.data(), data.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
            if (n == static_cast<ssize_t>(data.size()))
                return;
            require(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
            if (optional)
                return;
            check(until);
            alive();
            pollfd p{socketFd.value, POLLOUT, 0};
            require(poll(&p, 1, 5) >= 0);
        }

    }
    void finish() const { require(!shutdown(socketFd.value, SHUT_WR)); }
    void abandon() const { shutdown(socketFd.value, SHUT_RDWR); }
};

#endif
// The monitor outlives the transport on loss. A future never proves queue-slot
// retirement.
class Monitor {
    Worker &worker;
    const Worker::Ticket ticket;
    std::atomic<bool> stopping{false};
    std::atomic<Id> retired{0};
    std::thread thread;

  public:
    Monitor(Worker &w, const Worker::Ticket &t)
        : worker(w), ticket(t), thread([this] {
              while (!stopping && ticket.result.wait_for(5ms) != std::future_status::ready) {
              }
              while (!stopping) {
                  if (worker.wait_retired(ticket, 5ms)) {
                      retired = now();
                      return;
                  }
              }
          }) {}
    ~Monitor() {
        stopping = true;
        thread.join();
    }
    bool retirement(Id limit) const {
        while (!retired && now() < limit)
            std::this_thread::sleep_for(1ms);
        return retired && retired < limit;
    }
};
void serve(const Link &link, std::unique_ptr<Worker> &worker, History &history, Turn &turn,
           const std::string &conversation, bool warm = false) {
    const auto connected = now();
    auto d = p1::TurnDeadlines::at_connect(connected);
    auto hello = link.read(d.hello);
    const auto limits = negotiate(hello);
    require(!link.ready(0));
    const auto nonce = random16();
    auto session = random16();
    require(session != nonce && worker->instance());
    session.insert(session.end(), nonce.begin(), nonce.end());
    put(session, worker->instance(), 8);
    put(session, selfPid(), 4);
    put(session, 0, 4);
    const Id id = correlate(session, conversation, static_cast<unsigned>(turn.mode));
    turn.correlation = id;
    turn.researchSession.clear();
    for (auto byte : nonce) {
        constexpr char hexDigits[] = "0123456789abcdef";
        turn.researchSession += hexDigits[byte >> 4];
        turn.researchSession += hexDigits[byte & 15];
    }
    link.write(Caps, 1, 0, hello.payload, d.hello);
    link.write(Session, 1, 1, session, d.hello);
    const bool supplied = history.supplied();
    if (supplied)
        history.receive(link.read(d.prompt, false, true), id);
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (!turn.apRoot.empty()) {
        require(warm && turn.mode == Mode::Chat && limits.prompt == maxPrompt &&
                limits.body == maxBody && !turn.permissions && !turn.attachments);
        ap1::Channel io;
        io.fresh = [] {
            const auto bytes = random16();
            ap1::U u{};
            require(bytes.size() == u.size());
            std::copy(bytes.begin(), bytes.end(), u.begin());
            return u;
        };
        io.policy = {true, true, [&] {
            if (now() >= d.prompt) throw ap1::Error("TIMEOUT");
            check(d.prompt);
        }, turn.requiredScan};
        io.controlPending = [&] { return link.ready(0); };
        io.receive = [&] {
            const Id limit = std::min<Id>(now() + 5000, d.prompt);
#ifdef _WIN32
            return unpack(link.message(limit, 24 + 32768));
#else
            return unpack(link.record(limit, false, false, true));
#endif
        };
        io.send = [&](const Frame &msg) {
            const Id limit = d.delivery == p1::TurnDeadlines::kNever ? d.prompt : d.delivery;
            link.write(msg.type, msg.request, msg.sequence, msg.payload, limit);
        };
        turn.attachments = std::make_shared<ap1::Exchange>(std::move(io),
            ap1::Peer{session, conversation, turn.apRoot, ap1::priorPin(turn.apPin)}, true);
        turn.attachments->receive();
    }
#endif
    if (turn.mode == Mode::OpenPage) {
        const Frame url = link.read(d.prompt);
        require(url.request == 1 && url.type == Page && url.sequence == (supplied ? 2u : 1u));
        turn.url = text(url.payload, id, legacyPrompt);
    }
    Id promptDeadline = d.prompt;
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (turn.attachments) promptDeadline = std::min<Id>(d.prompt, now() + 5000);
#endif
    const Frame f = link.read(promptDeadline);
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (turn.attachments && f.type == 39) {
        turn.attachments->stopBeforePrompt(f);
        throw ap1::Error("CANCEL");
    }
#endif
    require(f.type == Prompt && f.request == 2 && !f.sequence);
    const auto admission = admitPrompt(f.payload, id, limits.prompt);
    const auto &user = admission.user;
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (turn.attachments) turn.attachments->prompt(user);
#endif
    check(d.prompt);
    turn.policy.promptComplete(d, connected, now());
    require(!link.ready(0));

    if (admission.diagnostic) {
        // No ticket was submitted. A refused peer cannot retain the pool
        // slot by delaying its terminal acknowledgement.
        if (!warm) {
            worker.reset();
            turn.reservation.retire();
        }
        link.write(Final, 2, 0, refusal(admission.diagnostic), d.accepted);
        d.final_written(now());
        link.finish();
        const auto receipt = link.read(d.receipt);
        require(receipt.type == Ack && receipt.request == 2 && receipt.sequence == 1 &&
                receipt.payload.empty());
        link.read(d.receipt, true);
        return;
    }
    // Capture contention before publishing Accepted. A queued worker may not
    // run until a faster peer has retired. Latch warnings for this generation
    // and let the existing typed pressure path report a revoked reservation.
    if (!turn.fixture) {
        const auto sample = observe(now());
        if (!turn.ledger.update(turn.policy, sample, now()))
            turn.renew(sample);
    }
    Worker::SubmitOptions opts;
    opts.adaptive = true;
    opts.preview = warm ? &turn.preview : nullptr;
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (turn.attachments) opts.preview = nullptr;
#endif
    opts.token_ceiling = turn.policy.tokens;
    opts.client_deadline_ms = d.turn;
    opts.client_max_body_bytes = limits.body;
    if (turn.mode != Mode::Chat)
        opts.intent = core::TaskIntent::Research;
    const auto t = worker->submit(user, opts);
    require(t.id && t.instance == worker->instance() && t.result.valid());
    std::optional<Monitor> monitor;
    try {
        monitor.emplace(*worker, t);
        Bytes accepted;
        put(accepted, t.id, 8);
        put(accepted, 0, 4);
        put(accepted, 1, 4);
        link.write(Accepted, 2, 0, accepted, d.accepted);
        unsigned input = 1, output = 1;
        // All effects and writes are serialized here. Write each owed ACK before
        // observing the next event (including the settlement which seals the
        // stream).
        while (t.result.wait_for(0ms) != std::future_status::ready) {
            check(d.settlement);
            // The engine owns its Deadline outcome. A deadline is not a client
            // Cancel.
            if (!link.ready(3))
                continue;
            const auto control = link.read(d.settlement);
            validateCancel(control, nonce, t.id, input);
            d.settlement_trigger(now());
            const auto observation = worker->cancel_observe(t.instance, t.id);
            const auto ack = cancelReply(observation, input++);
            link.write(CancelAck, 2, output++, ack, std::min(d.settlement, d.delivery));
        }
        check(d.settlement);
        d.sealed(now());
        const auto &result = t.result.get();
        const auto decision = p1::encode_final(result, t, turn.fixture, limits.body);
        require(decision.disposition == p1::FinalDisposition::Emit);
        const Bytes final(decision.payload.begin(), decision.payload.end());
        const auto &answer = result.typed.body;
        require(answer.size() <= limits.body && readLE(final, 24, 4) == answer.size() && !(final[36] & 2));
        const auto body = answer.empty() ? Bytes{} : packet(id, answer);
        // A stalled reader or absent Ack must not hold a loaded model or FIFO capacity.
        // The shared result remains owned by t after destruction of the worker.
        require(monitor->retirement(d.settlement));
        monitor.reset();
        if (!warm)
            worker.reset();
        const bool completed = final[0] == static_cast<unsigned>(core::TurnOutcome::Completed);
        Id expires = UINT64_MAX;
        if (warm) {
            require(worker->model_residency().loaded);
        } else if (completed && !turn.fixture && !(final[36] & 8))
            expires = turn.reservation.retireForReceipt(id);
        else
            turn.reservation.retire();
#ifdef NANSHE_DEV_LOCAL_TEXT
        bool lateStop = false;
#endif
        auto drain = [&](const Frame &control) {
            validateCancel(control, nonce, t.id, input);
            ++input;
#ifdef NANSHE_DEV_LOCAL_TEXT
            lateStop = true;
#endif
        };
        while (link.ready(0))
            drain(link.read(d.delivery));
#ifdef NANSHE_DEV_LOCAL_TEXT
        if (turn.attachments) {
            turn.attachments->deliver(t.id, completed, result.typed.outcome == core::TurnOutcome::Cancelled);
            require(answer.empty() || turn.attachments->evidence());
            turn.attachments->output(final);
        }
#endif
        if (turn.mode != Mode::Chat && !answer.empty()) {
            require(!turn.source.empty());
            link.write(Source, 2, output++, packet(id, turn.source), d.delivery);
        }
        if (!body.empty())
            link.write(Body, 2, output++, body, d.delivery);
        link.write(Final, 2, output, final, d.delivery);
        d.final_written(now());
        link.finish();
        for (;;) {
            const auto receipt = link.read(d.receipt);
            if (receipt.type == Cancel) {
                drain(receipt);
                continue;
            }
            require(receipt.type == Ack && receipt.request == 2 && receipt.sequence == input &&
                    receipt.payload.empty());
            break;
        }
        link.read(d.receipt, true);
        require(!(final[36] & 8));
#ifdef NANSHE_DEV_LOCAL_TEXT
        if (turn.attachments) {
            turn.attachments->ack();
            if (completed && lateStop) {
                turn.attachments->finish(false);
                throw ap1::Error("CANCEL");
            }
        }
#endif
        if (completed) {
            history.commit(id, user, answer, final, input, [&]() noexcept {
                if (warm)
                    return turn.reservation.acknowledge(t.id) && now() < d.receipt;
                return (turn.fixture || turn.reservation.consumeReceipt(id)) && now() < d.receipt;
            }, std::min(expires, d.receipt));
        }
#ifdef NANSHE_DEV_LOCAL_TEXT
        if (turn.attachments) turn.attachments->finish(completed);
#endif
    } catch (...) {
        if (!worker) {
            turn.reservation.retire();
            link.abandon();
            throw;
        }
        d.settlement_trigger(now());
        if (t.result.wait_for(0ms) != std::future_status::ready)
            worker->cancel(t);
        link.abandon();
        // A disconnected controller has no receipt authority. Give the
        // cancelled worker a bounded cooperative retirement window, but do
        // not treat the timeout as proof of retirement or release its model
        // reservation while the worker may still be alive. Worker destruction
        // retains its existing join/quarantine semantics.
        const Id observed = now();
        const Id retirementLimit = observed > UINT64_MAX - 10000 ? UINT64_MAX : observed + 10000;
        const auto limit = std::min(d.settlement, retirementLimit);
        bool confirmed = monitor && monitor->retirement(limit);
        // Monitor construction can itself fail under resource pressure.
        while (!monitor && !confirmed && now() < limit)
            confirmed = worker->wait_retired(t, 5ms);
        if (!confirmed)
            std::fputs("QUARANTINED: worker retirement unconfirmed, no reuse\n", stderr);
        throw;
    }
}
// Private operator supervision. Each inherited channel runs an unchanged,
// single-use Profile 1 transcript. Preview packets never enter that transcript.
void session(const Link &control, std::unique_ptr<Worker> &worker, History &history, Turn &turn,
             const std::string &key, const std::vector<int> &channels) {
    const auto loaded = worker->model_residency();
    require(loaded.loaded && loaded.reported && loaded.model);
    for (int fd : channels) {
        // Only settled time counts. A policy change cannot interrupt a turn.
        const auto settled = now();
        auto policy = ResidentIdle::read();
        auto refresh = settled + 250;
        for (;;) {
            const bool ready = control.ready(50);
            const auto clock = now();
            if (clock >= refresh) {
                policy = ResidentIdle::read();
                refresh = clock + 250;
            }
            const auto sample = observe(clock);
            const bool healthy = !turn.ledger.update(turn.policy, sample, now()) && turn.renew(sample);
            // An idle model has no outstanding request. Continue checking peer,
            // capacity and lease ownership regardless of optional expiry.
            using Decision = ResidentIdle::Decision;
            const auto decision = policy.decide(clock - settled, Reservation::waiting(), healthy);
            if (decision != Decision::Stay) {
                const char *why = decision == Decision::Governor ? "governor" :
                                  decision == Decision::Contention ? "queue" : "idle_timeout";
                std::fprintf(stderr, "NANSHE resident retirement=%s limit=%s\n",
                             why, label(turn.ledger.limit));
                control.notify(Bytes{'Y'});
#ifdef _WIN32
                // Keep the pinned process alive until the controller has consumed Yield.
                require(control.record(now() + 5000) == Bytes{'Q'});
#endif
                return;
            }
            if (ready) break;
        }
        auto command = control.record(now() + 5000);
        if (command == Bytes{'Q'}) {
            std::fputs("NANSHE resident retirement=controller_shutdown\n", stderr);
            return;
        }
#ifdef NANSHE_DEV_LOCAL_TEXT
        if (!turn.apRoot.empty()) {
            require(command == Bytes{'A','P','1'});
            command = Bytes{'N'};
        }
#endif
        require(turn.reservation.valid() && (command == Bytes{'N'} ||
                ((command.size() == 2 || (command.size() == 3 && command[2] > 0 &&
                  command[2] <= 31 && (command[1] & 48) == 48)) && command[0] == 'N' && command[1] >= 16 && command[1] < 64 &&
                 (command[1] == 32 || (command[1] & 16)))));
        turn.permissions = command.size() >= 2 ? command[1] & 31u : 0;
        if (command.size() == 3) turn.permissions |= unsigned(command[2]) << 5;
        unsigned sequence = 0;
        std::string summary;
        if (command.size() >= 2 && (command[1] & 32)) {
            turn.diagnostic = [&](const std::string &row) {
                const auto line = std::to_string(++sequence) + " " + row;
                if (sequence > 40 || summary.size() + line.size() + 1 > 4096) return;
                summary += line + "\n";
                auto data = packet(turn.correlation, line);
                data.insert(data.begin(), 'U');
                control.notify(data, true);
            };
        }
#ifdef _WIN32
        (void)fd;
        const auto name = win::token();
        control.notify(Bytes(name.begin(), name.end()));
        Link channel(control.copyPeer(), name, true, now() + 5000);
#else
        Link channel(fd);
#endif
        history.nextTurn();
        turn.correlation = 0;
        turn.researchStatus = [&control, &turn](const std::string &status) {
            auto data = packet(turn.correlation, status);
            data.insert(data.begin(), 'R');
            control.notify(data, true);
        };
        turn.preview = [&control, &turn, last = std::size_t{0}](std::string_view prefix) mutable {
            if (last >= 256 && prefix.size() < last + (last >= legacyBody ? 256 : 32))
                return;
            last = prefix.size();
            if (!prefix.empty() && prefix.size() <= maxBody && literal(std::string(prefix))) {
                auto data = packet(turn.correlation, std::string(prefix));
                data.insert(data.begin(), 'P');
                control.notify(data, true);
            }
        };
        channel.bootstrap();
        serve(channel, worker, history, turn, key, true);
        turn.preview = {};
        if (turn.diagnostic && turn.correlation) {
            const auto usage = observe(now());
            turn.report("end " + std::to_string(usage.rss.value_or(0)) + " " +
                        std::to_string(usage.peak.value_or(0)));
        }
        turn.diagnostic = {};
        turn.researchStatus = {};
        const auto current = worker->model_residency();
        require(current.loaded && current.model == loaded.model && current.load_serial == loaded.load_serial &&
                current.unload_count == loaded.unload_count);
        Bytes done{'D'};
        put(done, current.load_serial, 8);
        put(done, current.unload_count, 8);
        // Final replay replaces provisional observations even on a busy preview channel.
        if (!summary.empty()) {
            const auto snapshot = packet(turn.correlation, summary);
            done.insert(done.end(), snapshot.begin(), snapshot.end());
        }
        control.notify(done);
#ifdef _WIN32
        require(control.record(now() + 5000) == Bytes{'R'});
#endif
        if (!turn.reservation.valid()) {
            std::fputs("NANSHE resident retirement=lease_invalid\n", stderr);
            return;
        }
    }
    std::fputs("NANSHE resident retirement=channel_limit\n", stderr);
}
} // namespace

int launch(int argc, char **argv) {
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (argc == 2 && std::string(argv[1]) == "--describe-ap1-scan") {
        const auto trust = ap1::installedScanTrust();
        const bool configured = trust.begin && !trust.provider.empty() && trust.key != ap1::ScanPublicKey{};
        std::string pin;
        if (configured) {
            constexpr char hex[] = "0123456789abcdef";
            for (auto b : ap1::hash(ap1::Bytes(trust.key.begin(), trust.key.end()))) {
                pin += hex[b >> 4];
                pin += hex[b & 15];
            }
        }
        std::printf(R"({"contract":"nanshe.scan/1","mode":2,"policy":"%s","configured":%s,)"
                    R"("provider":"%s","pin_sha256":"%s","production":false})" "\n",
                    ap1::scanPolicy, configured ? "true" : "false", trust.provider.c_str(), pin.c_str());
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-ap1") {
        std::puts("AP1/1 disabled-by-default local-dev-text-v1 development only, not malware scanned");
        return 0;
    }
#endif
    if (argc == 2 && std::string(argv[1]) == "--describe-capacity") {
        std::printf(R"({"contract":"nanshe.capacity/1","prompt_bytes":%u,"body_bytes":%u,"snapshot_bytes":%u,"max_pairs":4,"mask":48})" "\n",
                    maxPrompt, maxBody, snapshotBytes);
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-longform") {
        std::puts(R"({"contract":"nanshe.longform/1","context_min":256,"context_max":16384,"step":256,"output_max":8192,"automatic":0,"generation_ms_min":1000,"generation_ms_max":3600000,"guard":16,"body_bytes":16384,"turns":16})");
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-idle") {
        const auto idle = ResidentIdle::read();
        std::printf(R"({"contract":"nanshe.idle/2","enabled":%s,"seconds":%u,"source":"%s"})",
                    idle.enabled ? "true" : "false", idle.seconds, idle.source);
        return 0;
    }
    if (argc == 3 && std::string(argv[1]) == "--resident-extensions") {
        describeExtensions(argv[2]);
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-contention") {
        std::puts(Reservation::contention().c_str());
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-pool") {
        std::puts(Reservation::snapshot().c_str());
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-resources") {
        const auto host = observe(now());
        const auto number = [](Count n) { return n ? std::to_string(*n) : std::string("null"); };
        Buffers device;
#ifdef PACKET_LLAMA
        constexpr bool cpu = true;
        device = nanshe::engine::llama::Llama_Engine::probe_cuda();
#else
        constexpr bool cpu = false;
#endif
        const bool vram = device.device && device.total_vram && device.free_vram <= device.total_vram;
        std::printf(
            R"({"contract":"nanshe.resources/1","cpu_build":%s,"cpu_threads":%s,"rss_bytes":%s,"ram_available_bytes":%s,"cuda_device":%s,"vram_free_bytes":%s,"vram_total_bytes":%s,"context_step":256,"max_context":2048,"max_report_bytes":2048})"
            "\n",
            cpu ? "true" : "false", number(host.host.cpu_threads).c_str(), number(host.rss).c_str(),
            number(host.host.ram_available).c_str(), device.device ? "true" : "false",
            vram ? number(device.free_vram).c_str() : "null",
            vram ? number(device.total_vram).c_str() : "null");
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-startup") {
        // Legacy service discovery has a closed schema. Keep supervision separate.
        std::fputs(
            R"({"contract":"nanshe.startup/1","service":"nanshe.nsh2-sdp1/1","max_load_ms":120000,"slots":1,"exits":{)",
            stdout);
        for (auto i = static_cast<unsigned>(Start::Missing); i <= static_cast<unsigned>(Start::Internal); ++i)
            std::printf("%s\"%u\":\"%s\"", i == static_cast<unsigned>(Start::Missing) ? "" : ",", i,
                        reason(static_cast<Start>(i)));
        std::puts("}}");
        return 0;
    }
    // Optional role preflight uses the same pure planner as the worker. No model or extension loads.
    if (argc == 2 && std::string(argv[1]) == "--resident-plan") {
        char data[maxPrompt + 2]{};
        const auto count = std::fread(data, 1, sizeof(data), stdin);
        require(count > 1 && count <= maxPrompt + 1 && !std::ferror(stdin));
        const unsigned mask = static_cast<unsigned char>(data[0]) - 64u;
        require(mask >= 16 && mask < 32);
        const std::string prompt(data + 1, count - 1);
        require(literal(prompt));
        std::puts(routeName(plan(mask, prompt)));
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-resident-research") {
#ifdef CORE_ROUTE_FIXTURE
        std::puts("scripted");
#elif defined(PACKET_NET)
        std::puts("live");
#else
        std::puts("unavailable");
#endif
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--describe-service") {
        // Offline local discovery. The peer must still negotiate the exact Hello.
        std::printf(
            R"({"contract":"nanshe.nsh2-sdp1/1","experimental":true,"mask":%u,"max_prompt":%u,"max_body":%u,"context_bytes":73728,"max_pairs":4,"profiles":["fixture")",
            features, legacyPrompt, legacyBody);
#ifdef PACKET_LLAMA
        std::fputs(",\"granite\",\"qwen4\"", stdout);
#endif
        std::fputs("],\"research\":", stdout);
#ifdef PACKET_NET
        std::fputs("true", stdout);
#else
        std::fputs("false", stdout);
#endif
#if defined(PACKET_LLAMA) && NANSHE_WITH_CUDA
        std::puts(",\"cuda_build\":true,\"online_default\":false}");
#else
        std::puts(",\"cuda_build\":false,\"online_default\":false}");
#endif
        return 0;
    }
    // No options supplied by packet content. One explicit launch per user
    // gesture.
#ifdef _WIN32
#ifdef NANSHE_DEV_LOCAL_TEXT
    const bool requiredScan = argc >= 11 && std::string(argv[1]) == "--windows-resident-ap1-scan";
    const bool attachments = requiredScan || (argc >= 11 && std::string(argv[1]) == "--windows-resident-ap1");
#else
    const bool attachments = false;
#endif
    const bool resident = attachments || (argc >= 11 && std::string(argv[1]) == "--windows-resident");
    require(argc >= 10 && argc <= 26 && (resident || std::string(argv[1]) == "--windows"));
    std::vector<int> channels;
    if (resident)
        channels.resize(attachments ? 1 : 16);
    auto parent = win::launcher(argv[9]);
    constexpr int modelIndex = 10;
#else
    const bool switching = argc >= 10 && std::string(argv[1]) == "--resident-switch";
#ifdef NANSHE_DEV_LOCAL_TEXT
    const bool requiredScan = argc >= 10 && std::string(argv[1]) == "--resident-ap1-scan";
    const bool attachments = requiredScan || (argc >= 10 && std::string(argv[1]) == "--resident-ap1");
#else
    const bool attachments = false;
#endif
    const bool resident = attachments || switching || (argc >= 10 && std::string(argv[1]) == "--resident");
    require(argc >= 8 && argc <= 24 && (resident || std::string(argv[1]) == "--inherited"));
    constexpr int modelIndex = 8;
#endif
    Turn turn;
    turn.resident = resident;
    const std::string route = argv[5], network = argv[6], backend = argv[7];
    if (route == "search-open-first")
        turn.mode = Mode::SearchAndOpenFirst;
    else if (route == "page")
        turn.mode = Mode::OpenPage;
    else
        require(route == "chat");
    turn.fixture = backend == "fixture";
    int first = modelIndex;
    if (!turn.fixture) {
        require(argc > first);
        turn.model = argv[first++];
    }
#ifndef _WIN32
    std::vector<int> channels;
    if (resident) {
        require(!turn.fixture && route == "chat" && network == "offline" && first < argc);
        std::string_view list(argv[first++]);
        while (!list.empty()) {
            int fd = 0;
            auto item = list.substr(0, list.find(','));
            const auto end = item.data() + item.size();
            auto parsed = std::from_chars(item.data(), end, fd);
            require(parsed.ec == std::errc{} && parsed.ptr == end && fd > 2 && channels.size() < 16 &&
                    std::find(channels.begin(), channels.end(), fd) == channels.end());
            channels.push_back(fd);
            if (item.size() == list.size())
                break;
            list.remove_prefix(item.size() + 1);
            require(!list.empty());
        }
        require(!channels.empty());
    }
#endif
    const bool supervised = !turn.fixture && argc > first && std::string(argv[first]) == "--startup-v1";
    if (supervised)
        ++first;
    if (supervised && first < argc && std::string(argv[first]) == "--resources-v1") {
        turn.ledger.report = true;
        ++first;
    }
    turn.policy = options(backend, std::vector<std::string>(argv + first, argv + argc));
    require(!turn.policy.generationMs || resident);
    if (resident)
        turn.policy.validateResident(supervised, turn.ledger.report, !turn.fixture && route == "chat" && network == "offline");
#ifdef NANSHE_DEV_LOCAL_TEXT
    if (attachments) {
        require(channels.size() == 1 && supervised && turn.policy.qwen && turn.policy.generationMs &&
                route == "chat" && network == "offline");
        turn.requiredScan = requiredScan;
        turn.apRoot = argv[2];
        turn.apPin = argv[4];
        require(!turn.apRoot.empty());
        ap1::Journal::maintain(turn.apRoot);
    }
#endif
    turn.online = network == "online";
    turn.scriptedWeb = network == "scripted";
    require(network == "offline" || (turn.mode != Mode::Chat &&
                                     ((turn.online && !turn.fixture) || (turn.scriptedWeb && turn.fixture))));
#ifndef PACKET_NET
    require(network == "offline");
#endif
    turn.startup.deadline = now() + turn.policy.loadMs;
#ifndef _WIN32
    Link link;
    if (switching) link.notify(Bytes{'L'});
    turn.startup.cancelled = [&link] { return link.ready(0); };
#endif
    turn.extensionDir = std::string(argv[2]) + "/extensions";
#ifdef PACKET_NET
    if (resident && !attachments) registerResearch(turn);
#endif
    History history(argv[2], argv[3], argv[4], turn.fixture);
#ifdef _WIN32
    turn.startup.cancelled = [&] {
        return WaitForSingleObject(parent.get(), 0) != WAIT_TIMEOUT || (supervised && !history.startupHeld());
    };
#endif
    std::unique_ptr<Worker> worker;
    // Report only after joining. A report can never replace, grant or revoke a receipt.
    auto report = [&]() noexcept {
        if (!turn.ledger.report)
            return;
        try {
            const auto host = observe(now());
            turn.ledger.finalRss = host.rss;
            if (host.peak && (!turn.ledger.peak || *host.peak > *turn.ledger.peak))
                turn.ledger.peak = host.peak;
            const auto data = turn.ledger.json(turn.policy);
#ifdef _WIN32
            history.resourceReport(data);
#else
            std::puts(data.c_str());
#endif
        } catch (...) {
            std::fputs("resource report unavailable\n", stderr);
        }
    };
    // Snapshot reporting can block on a slow controller. Release the charge
    // after positive join and engine destruction, before writing diagnostics.
    auto retire = [&] {
        worker.reset();
        turn.reservation.retire();
        report();
    };
    const auto fault = attempt([&] {
        auto engine = makeEngine(turn, history);
        if (!turn.fixture)
            turn.startup.check();
        worker = std::make_unique<Worker>(std::move(engine), 1, maxPrompt, core::InferenceDispatchQueue::Domain::ResidentChat);
        if (!turn.fixture)
            turn.startup.check();
    });
    if (fault != Start::Ready) {
        std::fprintf(stderr, "NANSHE startup/1 profile=%s backend=%s reason=%s\n",
                     turn.fixture       ? "fixture"
                     : turn.policy.qwen ? "qwen4"
                                        : "granite",
                     turn.policy.gpuLayers ? "cuda" : "cpu", reason(fault));
        if (fault == Start::Allocation)
            turn.ledger.blocked(Limit::Allocation);
        retire();
        return supervised ? static_cast<int>(fault) : 2;
    }
    turn.startup.cancelled = {};
#ifdef _WIN32
    Link link(std::move(parent), argv[8], true, now() + 5000);
#else
    link.bootstrap();
#endif
    try {
        if (resident) {
#ifdef _WIN32
            link.bootstrap();
#endif
            session(link, worker, history, turn, argv[3], channels);
        } else
            serve(link, worker, history, turn, argv[3]);
    } catch (...) {
        retire();
        throw;
    }
    retire();
    return 0;
}
} // namespace interop
#ifdef _WIN32
int wmain(int argc, wchar_t **input) {
    try {
        std::vector<std::string> args;
        for (int i = 0; i < argc; ++i)
            args.push_back(interop::win::utf8(input[i]));
        std::vector<char *> ptrs;
        for (auto &arg : args)
            ptrs.push_back(arg.data());
        auto argv = ptrs.data();
#else
int main(int argc, char **argv) {
    // A controller can disappear with stderr still attached to its pipe.
    // Return the protocol failure even when reporting it would raise SIGPIPE.
    if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        return 2;
    try {
#endif
        return interop::launch(argc, argv);
    } catch (...) {
        std::fputs("NSH2 exchange failed closed\n", stderr);
        return 2;
    }
}
