#ifdef B03_PROCESS_TEST
#include "DevProcess.h"
#else
#include "WinLaunch.h"
#include "WinSecurity.h"
#endif
#include <algorithm>
#include <iostream>
#include <filesystem>

namespace {
using namespace interop;
using namespace interop::win;
const std::string first(32, '1'), second(32, '2');
const std::string page = "https://en.wikipedia.org/wiki/Willow";
std::wstring executable;
std::string pin(const Bytes &b) {
    auto hash = dp::sha256(b);
    std::string s;
    for (auto x : hash) {
        constexpr char hex[] = "0123456789abcdef";
        s += hex[x >> 4];
        s += hex[x & 15];
    }
    return s;
}
Options options(std::string key = first, const Bytes &prior = {}, unsigned route = 0, bool web = false) {
    Options o;
    o.executable = executable;
    o.key = std::move(key);
    if (!prior.empty())
        o.pin = pin(prior);
    o.route = route == 2 ? "page" : route == 1 ? "search-open-first" : "chat";
    if (web)
        o.network = "scripted";
    return o;
}
struct Exchange {
    const Id launchAt = now();
    Child process;
    Link &link;
    Id limit = now() + 10000, cid = 0, ticket = 0;
    Bytes session, nonce;
    std::string body, source;
    unsigned seq = 1, input = 1;
    explicit Exchange(const Options &o) : process(o), link(process.connect(now() + 5000)) {
        Bytes hello;
        put(hello, maxBody, 4);
        put(hello, maxPrompt, 4);
        put(hello, features, 4);
        link.write(Hello, 1, 0, hello, limit);
        NSH_LOCAL_CHECK(receive(Caps, 1, 0) == hello);
        session = receive(Session, 1, 1);
        NSH_LOCAL_CHECK(session.size() == 48 && readLE(session, 32, 8) &&
                        readLE(session, 40, 4) == link.identity() && readLE(session, 44, 4) == 0);
        nonce.assign(session.begin() + 16, session.begin() + 32);
        NSH_LOCAL_CHECK(nonce != Bytes(16) && !std::equal(nonce.begin(), nonce.end(), session.begin()));
        cid = correlate(session, o.key, o.route == "chat" ? 0 : o.route == "page" ? 2 : 1);
    }
    Frame next() { return unpack(link.message(limit, 24 + maxBody + textOverhead)); }
    Bytes receive(unsigned type, Id req, unsigned index) {
        auto f = next();
        NSH_LOCAL_CHECK(f.type == type && f.request == req && f.sequence == index);
        return f.payload;
    }
    void context(const Bytes &b) {
        dp::Packet p;
        p.kind = dp::PacketKind::PassiveBinary;
        p.correlation_id = cid;
        p.mime = "application/octet-stream";
        p.payload = b;
        p.content_sha256 = dp::sha256(b);
        Bytes encoded;
        NSH_LOCAL_CHECK(dp::encode_packet(p, encoded));
        link.write(Context, 1, 1, encoded, limit);
    }
    void prompt(const std::string &s) {
        link.write(Prompt, 2, 0, packet(cid, s), limit);
        auto accepted = receive(Accepted, 2, 0);
        NSH_LOCAL_CHECK(accepted.size() == 16 && readLE(accepted, 8, 8) == Id(1) << 32);
        ticket = readLE(accepted, 0, 8);
        NSH_LOCAL_CHECK(ticket != 0);
    }
    void cancel(bool wrong = false) {
        Bytes b = nonce;
        put(b, ticket + wrong, 8);
        link.write(Cancel, 2, input++, b, limit);
    }
    void terminal(unsigned expected, unsigned backend = 4) {
        auto f = next();
        if (f.type == Source) {
            NSH_LOCAL_CHECK(f.request == 2 && f.sequence == seq++);
            source = text(f.payload, cid, 4096);
            f = next();
        }
        if (f.type == Body) {
            NSH_LOCAL_CHECK(f.request == 2 && f.sequence == seq++);
            body = text(f.payload, cid, maxBody);
            f = next();
        }
        const auto &b = f.payload;
        auto digest = dp::sha256(Bytes(body.begin(), body.end()));
        NSH_LOCAL_CHECK(f.type == Final && f.request == 2 && f.sequence == seq && b.size() == 80 &&
                        b[0] == expected && readLE(b, 40, 8) == ticket && readLE(b, 24, 4) == body.size() &&
                        std::equal(digest.begin(), digest.end(), b.begin() + 48) &&
                        (expected != 1 || (!body.empty() && b[3] == backend)) &&
                        (expected != 5 || (b[1] == 8 && b[36] == 1)));
        NSH_LOCAL_CHECK(link.message(limit, 1).empty());
    }
    Bytes commit() {
        link.write(Ack, 2, input, {}, limit);
        link.finish();
        return process.retire(now() + 10000);
    }
    void rejected() {
        // A guard rejection cannot be proved by waiting for the 5 s receipt
        // or 10 s prompt timeout. The deadline starts before this connection.
        const auto bound = std::min<Id>(launchAt + 9000, now() + 3000);
        NSH_LOCAL_CHECK(process.retire(bound, 2).empty());
    }
};
void restart() {
    Exchange one(options());
    one.prompt("willow 732");
    one.terminal(1);
    auto saved = one.commit();
    NSH_LOCAL_CHECK(!saved.empty() && one.body == "Fixture: willow 732");
    Exchange two(options(first, saved));
    NSH_LOCAL_CHECK(one.nonce != two.nonce && one.cid != two.cid);
    two.context(saved);
    two.prompt("recall");
    two.terminal(1);
    NSH_LOCAL_CHECK(two.body.find("Prior assistant: Fixture: willow 732") != std::string::npos &&
                    two.commit() != saved);
    Exchange other(options(second));
    other.prompt("recall");
    other.terminal(1);
    NSH_LOCAL_CHECK(other.body.find("732") == std::string::npos && !other.commit().empty());
    Exchange crossed(options(second, saved));
    crossed.context(saved);
    crossed.rejected();
    dp::Packet history;
    NSH_LOCAL_CHECK(dp::decode_packet(saved, history) && history.payload.size() > 83 &&
                    history.payload[46] == 1 && !history.payload[83]);
    history.payload[83] = 1; // CancelRecorded cannot coexist with Ack sequence 1.
    history.content_sha256 = dp::sha256(history.payload);
    Bytes inconsistent;
    NSH_LOCAL_CHECK(dp::encode_packet(history, inconsistent));
    Exchange invalidReceipt(options(first, inconsistent));
    invalidReceipt.context(inconsistent);
    invalidReceipt.rejected();
    Exchange corrupt(options(first, saved));
    saved.back() ^= 1;
    corrupt.context(saved);
    corrupt.rejected();
}
void stop() {
    Exchange running(options());
    running.prompt("slow");
    running.cancel();
    auto a = running.receive(CancelAck, 2, running.seq++);
    NSH_LOCAL_CHECK(a.size() == 8 && readLE(a, 4, 4) == 1 && !a[3] &&
                    p1::cancel_ack_pair_valid(static_cast<uint16_t>(readLE(a, 0, 2)), a[2]));
    running.terminal(5);
    NSH_LOCAL_CHECK(running.commit().empty());
    Exchange late(options());
    late.prompt("sealed");
    late.terminal(1);
    late.cancel(); // crossed seal consumes one input sequence and cannot change Final
    NSH_LOCAL_CHECK(!late.commit().empty());
    Exchange mismatch(options());
    mismatch.prompt("slow");
    mismatch.cancel(true);
    mismatch.rejected();
    Exchange failed(options());
    failed.prompt("fail");
    failed.terminal(4);
    NSH_LOCAL_CHECK(failed.commit().empty());
}
void negative() {
    // Reject legacy, unknown and malformed Hello records before admission.
    for (unsigned i = 0; i != 4; ++i) {
        const auto bindStarted = now();
        Child child(options());
        auto &link = child.connect(now() + 5000);
        Bytes hello;
        put(hello, maxBody, 4);
        put(hello, i == 2 ? 0 : maxPrompt, 4);
        put(hello, i == 0 ? 0x10 : i == 1 ? 0x70 : features, 4);
        link.write(Hello, 1, i == 3 ? 1 : 0, hello, now() + 5000);
        NSH_LOCAL_CHECK(child.retire(bindStarted + 4000, 2).empty());
    }
    for (unsigned i = 0; i < 9; ++i) {
        Exchange x(options());
        auto b = packet(x.cid, "hello");
        switch (i) {
        case 0:
            b.back() ^= 1;
            break;
        case 1:
            b[0] = 'X';
            break;
        case 2:
            b[12] ^= 1;
            break;
        case 3:
            b[64] = 'X';
            break;
        case 4:
            b.resize(74 + maxPrompt + 1);
            break;
        case 5:
            b = Bytes{'r', 'a', 'w'};
            break;
        case 6:
            b[6] = 2;
            break;
        case 7:
            b.pop_back();
            break;
        default:
            break;
        }
        x.link.write(Prompt, 2, i == 8 ? 1 : 0, b, x.limit);
        x.rejected();
    }
    Exchange duplicate(options());
    duplicate.prompt("slow");
    duplicate.link.write(Prompt, 2, 0, packet(duplicate.cid, "slow"), duplicate.limit);
    duplicate.rejected();
}
void loss() {
    Exchange orphan(options());
    orphan.prompt("slow");
    orphan.process.disconnect();
    orphan.rejected();
    Exchange lost(options());
    lost.prompt("lost receipt");
    lost.terminal(1);
    lost.link.finish();
    lost.rejected();
    Exchange trailing(options());
    trailing.prompt("trailing");
    trailing.terminal(1);
    trailing.link.write(Ack, 2, 1, {}, trailing.limit);
    trailing.link.write(Ack, 2, 2, {}, trailing.limit);
    trailing.rejected();
    Exchange silence(options());
    const auto sentAt = now();
    silence.prompt("no eof");
    silence.terminal(1);
    silence.link.write(Ack, 2, 1, {}, silence.limit);
    // These are deliberate deadline tests. Neither absence may be mistaken
    // for immediate rejection or positive End.
    NSH_LOCAL_CHECK(silence.process.retire(now() + 10000, 2).empty() && now() >= sentAt + 4000);
    Child stalled(options());
    stalled.connect(now() + 5000);
    NSH_LOCAL_CHECK(stalled.retire(now() + 8000, 2).empty());
}
void research() {
    Exchange offline(options(first, {}, 1));
    offline.prompt("willow");
    offline.terminal(3);
    NSH_LOCAL_CHECK(offline.body.empty() && offline.source.empty() && offline.commit().empty());
#ifdef PACKET_NET
    for (unsigned i = 0; i < 5; ++i) {
        Exchange x(options(first, {}, i ? 2 : 1, true));
        if (i)
            x.link.write(Page, 1, 1,
                         packet(x.cid, page + (i == 2   ? "BadTLS"
                                               : i == 3 ? "BadPeer"
                                               : i == 4 ? "Oversize"
                                                        : "")),
                         x.limit);
        x.prompt("willow");
        x.terminal(i < 2 ? 1 : 3);
        if (i < 2)
            NSH_LOCAL_CHECK(x.source.find(page) != std::string::npos &&
                            x.body == "White willow is Salix alba [1]." && !x.commit().empty());
        else
            NSH_LOCAL_CHECK(x.source.empty() && x.body.empty() && x.commit().empty());
    }
#endif
}

template <class F> void refused(F fn) {
    bool failed = false;
    try {
        fn();
    } catch (const std::runtime_error &) {
        failed = true;
    }
    NSH_LOCAL_CHECK(failed);
}
#ifndef B03_PROCESS_TEST
// Enabled only in a model-enabled build, with offline generated assets.
void modelStartup(const std::wstring &granite, const std::wstring &qwen) {
    auto launch = options();
    launch.model = granite;
    launch.supervised = true;
    launch.report = true;
    launch.policy.threads = 1;
    launch.policy.ramMiB = 1;
    {
        std::cerr << "startup phase=low-budget refusal" << std::endl;
        Child under(launch);
        refused([&] { Child busy(launch); });
        refused([&] { under.connect(now() + 10000); });
        // Ledger::choose cannot fit the fixed scratch charge in 1 MiB.
        // Host pressure is a separate veto and must not mask this assertion.
        NSH_LOCAL_CHECK(under.retire(now() + 5000, 51).empty());
        NSH_LOCAL_CHECK(under.resourceReport().find(R"("limit":"buffer_budget")") != std::string::npos);
    }
    {
        auto measured = launch;
        measured.policy.ramMiB = 0;
        measured.policy.rssMiB = 1;
        std::cerr << "startup phase=measured working set refusal" << std::endl;
        Child pressure(measured);
        refused([&] { pressure.connect(now() + 10000); });
        NSH_LOCAL_CHECK(pressure.retire(now() + 5000, 52).empty());
        NSH_LOCAL_CHECK(pressure.resourceReport().find(R"("limit":"rss_ceiling")") != std::string::npos);
    }
    launch.policy.ramMiB = 65;
    for (bool useQwen : {false, true}) {
        launch.model = useQwen ? qwen : granite;
        launch.policy.qwen = useQwen;
        {
            std::cerr << "startup phase=stop" << std::endl;
            Child cancelled(launch);
            std::atomic<bool> stop{true};
            refused([&] { cancelled.connect(now() + 10000, &stop); });
            NSH_LOCAL_CHECK(WaitForSingleObject(cancelled.process(), 10000) == WAIT_OBJECT_0);
            DWORD code = 0;
            NSH_LOCAL_CHECK(GetExitCodeProcess(cancelled.process(), &code) && (code == 54 || code == 2));
            NSH_LOCAL_CHECK(cancelled.retire(now() + 5000, code).empty());
        }
        std::cerr << "startup profile=" << (useQwen ? "qwen4" : "granite")
                  << " phase=first ram_mib=" << launch.policy.ramMiB << std::endl;
        Exchange one(launch);
        one.prompt("hello");
        one.terminal(1, 1);
        auto saved = one.commit();
        NSH_LOCAL_CHECK(one.process.resourceReport().find("nanshe.resources/1") != std::string::npos);
        NSH_LOCAL_CHECK(one.body == "Z" && !saved.empty());
        launch.pin = pin(saved);
        std::cerr << "startup phase=resume" << std::endl;
        Exchange two(launch);
        two.context(saved);
        two.prompt("again");
        two.terminal(1, 1);
        auto next = two.commit();
        NSH_LOCAL_CHECK(two.body == "Z" && !next.empty() && next != saved && one.cid != two.cid);
        launch.pin = "new";
    }
}
void peer() {
    // The kernel object and SID must match as well as the numeric PID.
    auto invalid = options();
    invalid.network = "online";
    refused([&] { Child forbidden(invalid); });
    invalid.network = "scripted";
    refused([&] { Child forbidden(invalid); });
    Handle privateEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    NSH_LOCAL_CHECK(bool(privateEvent));
    refused([&] { launchOne(executable, L"unused", privateEvent.get()); });
    Child p(options());
    refused([&] { authenticate(p.process(), GetCurrentProcessId()); });
    refused([&] { authenticate(GetCurrentProcess(), GetCurrentProcessId()); });
    refused([&] { launcher("0"); });
    refused([&] { launcher("-1"); });
    p.connect(now() + 5000);
    p.disconnect();
    NSH_LOCAL_CHECK(p.retire(now() + 10000, 2).empty());
    Security sec(true);
    auto name = L"\\\\.\\pipe\\SalixNanshe-B02-" + wide(token()) + L"-c2s";
    Handle h(CreateNamedPipeW(name.c_str(),
                              PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                              PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096,
                              4096, 5000, sec.attributes()));
    NSH_LOCAL_CHECK(bool(h));
    sec.verify(h.get());
    // An owner-only ACL can still be wrong for a pipe. The file grant
    // includes rights explicitly forbidden on this channel.
    refused([&] { Security(false).verify(h.get()); });
    // CreateFile opens the client end. Its success on bit 4 alone does
    // not establish server creation authority. Test the actual descriptor
    // against an impersonation token, then try a real second server.
    sec.verifyPipeAccess(h.get());
    refused([&] { openClient(name, FILE_CREATE_PIPE_INSTANCE); });
    refused([&] { openClient(name, accessMask | FILE_CREATE_PIPE_INSTANCE); });
    refused([&] { openClient(name, GENERIC_WRITE); });
    auto spareName = name + L"-spare";
    const DWORD mode = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS;
    Handle firstServer(CreateNamedPipeW(spareName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                       mode, 2, 4096, 4096, 5000, sec.attributes()));
    NSH_LOCAL_CHECK(bool(firstServer));
    sec.verify(firstServer.get());
    // No FIRST_INSTANCE flag and capacity for another instance. Neither
    // name collision nor a full pipe can stand in for an ACL refusal.
    Handle secondServer(CreateNamedPipeW(spareName.c_str(), PIPE_ACCESS_DUPLEX,
                                        mode, 2, 4096, 4096, 5000, sec.attributes()));
    const DWORD secondStatus = secondServer ? ERROR_SUCCESS : GetLastError();
    NSH_LOCAL_CHECK(!secondServer && secondStatus == ERROR_ACCESS_DENIED);
    {
        constexpr DWORD access = GENERIC_WRITE;
        HANDLE raw = CreateFileW(name.c_str(), access, 0, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED, nullptr);
        const DWORD status = raw == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        Handle denied(raw);
        // Capture the outcome before Handle destruction or any diagnostic
        // call changes the thread-local last-error value. A successful open
        // is a security failure even when GetLastError() happens to be zero.
        if (denied || status != ERROR_ACCESS_DENIED) {
            std::cerr << "pipe ACL requested=" << access << " opened=" << bool(denied)
                      << " status=" << status << '\n';
            fail(__FILE__, __LINE__, denied ? ERROR_INVALID_ACCESS : status);
        }
    }
    // A second server instance and a pre-existing receiver name both fail closed.
    Handle clash(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                  PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                  4096, 4096, 5000, sec.attributes()));
    NSH_LOCAL_CHECK(!clash);
}
void storage() {
    wchar_t root[MAX_PATH + 1]{};
    auto n = GetTempPathW(MAX_PATH, root);
    NSH_LOCAL_CHECK(n && n < MAX_PATH);
    auto path = utf8(root) + "B02-" + token();
    const auto file = first + ".sdp";
    auto full = wide(path + "\\" + file), alias = full + L".alias";
    {
        Store s(path, true);
        NSH_LOCAL_CHECK(s.takeReport().empty());
        s.publishReport("one");
        refused([&] { s.publishReport("two"); });
        NSH_LOCAL_CHECK(s.takeReport() == "one" && s.takeReport().empty());
        refused([&] { s.publishReport(std::string(2049, 'x')); });
        require(!s.startupHeld());
        {
            auto permit = s.holdStartup();
            require(s.startupHeld());
            refused([&] { s.holdStartup(); });
        }
        require(!s.startupHeld());
        refused([&] { Store concurrent(path); });
        refused([&] { s.load("../file"); });
        refused([&] { s.load(first + ".sdp:stream"); });
        refused([&] { Store bad(path + "\\.."); });
        NSH_LOCAL_CHECK(s.load(file).empty());
        const auto allow = [] { return true; };
        s.publish(file, 1, Bytes{1, 2}, allow);
        refused([&] { s.publish(file, 2, Bytes{3, 4}, [] { return false; }); });
        NSH_LOCAL_CHECK(s.load(file) == (Bytes{1, 2}));
        const auto pending = full + L".pending";
        s.publish(file, 2, Bytes{3, 4}, [&] {
            HANDLE raw = CreateFileW(pending.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            const DWORD error = raw == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
            Handle competing(raw);
            return !competing && error == ERROR_SHARING_VIOLATION;
        });
        {
            Security security(false);
            Handle orphan(CreateFileW(pending.c_str(), GENERIC_WRITE, 0, security.attributes(),
                                      CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            NSH_LOCAL_CHECK(bool(orphan));
        }
        NSH_LOCAL_CHECK(s.load(file) == Bytes({3, 4}));
        NSH_LOCAL_CHECK(CreateHardLinkW(alias.c_str(), full.c_str(), nullptr) != 0);
        refused([&] { s.load(file); });
        NSH_LOCAL_CHECK(DeleteFileW(alias.c_str()) != 0);
    }
    {
        Store reopen(path);
        reopen.discardPending(file);
        NSH_LOCAL_CHECK(GetFileAttributesW((full + L".pending").c_str()) == INVALID_FILE_ATTRIBUTES &&
                        GetLastError() == ERROR_FILE_NOT_FOUND);
        NSH_LOCAL_CHECK(reopen.load(file) == Bytes({3, 4}));
        NSH_LOCAL_CHECK(DeleteFileW(full.c_str()) != 0);
    }
    NSH_LOCAL_CHECK(RemoveDirectoryW(wide(path).c_str()) != 0);
}
// The outer job remains open throughout observation and accounts for both
// processes. A dying controller cannot manufacture a receipt by closing handles.
void crashController(const std::wstring &root) {
    NSH_LOCAL_CHECK(SetEnvironmentVariableW(L"TMP", root.c_str()) &&
                    SetEnvironmentVariableW(L"TEMP", root.c_str()));
    Exchange x(options());
    x.prompt("unacknowledged");
    x.terminal(1);
    ExitProcess(71); // deliberately skip Ack, End and all C++ destructors
}
void crash(const std::wstring &self) {
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH + 1]{};
    auto n = GetTempPathW(MAX_PATH, temp);
    NSH_LOCAL_CHECK(n && n < MAX_PATH);
    auto root = std::wstring(temp) + L"crash-" + wide(token());
    {
        Store create(utf8(root), true);
    }
    Handle job(CreateJobObjectW(nullptr, nullptr));
    Handle gate(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    NSH_LOCAL_CHECK(job && gate);
    // The child waits on the test-only gate until membership has been verified.
    NSH_LOCAL_CHECK(SetHandleInformation(gate.get(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) != 0);
    std::wstring cmd = L"\"" + self + L"\" \"" + executable + L"\" crash-child \"" + root + L"\" " +
                       std::to_wstring(reinterpret_cast<uintptr_t>(gate.get()));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    NSH_LOCAL_CHECK(SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                           &limits, sizeof limits));
    Handle controller = launchOne(self, std::move(cmd), gate.get(), job.get());
    DWORD status = 0;
    BOOL member = FALSE;
    NSH_LOCAL_CHECK(IsProcessInJob(controller.get(), job.get(), &member) && member &&
                    SetEvent(gate.get()) &&
                    WaitForSingleObject(controller.get(), 20000) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(controller.get(), &status) && status == 71);
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    // Both invariants must hold in ONE sample. A second accounting poll
    // can reveal a child that was still absent from the initial snapshot.
    const auto limit = now() + 15000;
    for (;;) {
        NSH_LOCAL_CHECK(QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation,
                                                  &info, sizeof info, nullptr));
        const auto outcome = accounting(info.TotalProcesses, info.ActiveProcesses, now() >= limit);
        if (outcome == Retirement::Clean)
            break;
        if (outcome == Retirement::Failed) {
            std::cerr << "crash job total=" << info.TotalProcesses << " active=" << info.ActiveProcesses
                      << " terminated=" << info.TotalTerminatedProcesses << '\n';
            // Only numeric membership, never process names or command lines.
            alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST) BYTE storage[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) +
                                                                 15 * sizeof(ULONG_PTR)]{};
            auto *members = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST *>(storage);
            if (QueryInformationJobObject(job.get(), JobObjectBasicProcessIdList, members,
                                          static_cast<DWORD>(sizeof storage), nullptr)) {
                std::cerr << "controller PID=" << GetProcessId(controller.get()) << " job PIDs";
                for (DWORD i = 0; i < members->NumberOfProcessIdsInList && i < 16; ++i)
                    std::cerr << ' ' << members->ProcessIdList[i];
                std::cerr << std::endl;
            }
            fail(__FILE__, __LINE__, info.TotalProcesses > 2 ? ERROR_INVALID_DATA : ERROR_TIMEOUT);
        }
        Sleep(5);
    }
    unsigned count = 0;
    for (auto &entry : fs::directory_iterator(root)) {
        NSH_LOCAL_CHECK(++count == 1 && entry.path().filename().wstring().find(L"Nanshe-") == 0);
        {
            Store check(utf8(entry.path().wstring()));
            NSH_LOCAL_CHECK(check.load(first + ".sdp").empty());
        }
        NSH_LOCAL_CHECK(RemoveDirectoryW(entry.path().c_str()) != 0);
    }
    NSH_LOCAL_CHECK(count == 1 && RemoveDirectoryW(root.c_str()));
    // A fresh peer must complete the normal authenticated exchange after loss.
    Exchange recovered(options());
    recovered.prompt("after crash");
    recovered.terminal(1);
    NSH_LOCAL_CHECK(!recovered.commit().empty() && recovered.body == "Fixture: after crash");
}
#endif
} // namespace
#ifdef B03_PROCESS_TEST
int main(int argc, char **argv) {
    try {
        NSH_LOCAL_CHECK(argc == 3);
        executable = std::filesystem::path(argv[1]).wstring();
        std::string group = argv[2];
        if (group == "restart")
            restart();
#else
int wmain(int argc, wchar_t **argv) {
    try {
        NSH_LOCAL_CHECK(argc == 3 || argc == 5);
        executable = argv[1];
        auto group = utf8(argv[2]);
        if (group == "startup") {
            NSH_LOCAL_CHECK(argc == 5);
            modelStartup(argv[3], argv[4]);
            std::cout << "PASS controller model startup, busy, cancellation, CPU receipt and restart\n";
            return 0;
        }
        if (group == "crash-child") {
            NSH_LOCAL_CHECK(argc == 5);
            Handle gate(reinterpret_cast<HANDLE>(std::stoull(argv[4])));
            NSH_LOCAL_CHECK(WaitForSingleObject(gate.get(), 5000) == WAIT_OBJECT_0);
            crashController(argv[3]);
        }
        NSH_LOCAL_CHECK(argc == 3);
        if (group == "crash")
            crash(argv[0]);
        else if (group == "restart")
            restart();
#endif
        else if (group == "stop")
            stop();
        else if (group == "negative")
            negative();
        else if (group == "loss")
            loss();
        else if (group == "research")
            research();
#ifndef B03_PROCESS_TEST
        else if (group == "peer")
            peer();
        else if (group == "store")
            storage();
#endif
        else
            NSH_LOCAL_CHECK(false);
        std::cout << "PASS controller " << group << "\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Controller witness failed: " << e.what() << "\n";
        return 2;
    }
}
