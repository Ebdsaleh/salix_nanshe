#include "WinSecurity.h"
#include <algorithm>
#include <bcrypt.h>
#include <charconv>
#include <core/GenerationTurn.h>
#include <tlhelp32.h>

namespace interop::win {
Id now() { return core::SteadyMonoClock{}.now_ms(); }
Bytes random16() {
    Bytes value(16);
    NSH_LOCAL_CHECK(BCryptGenRandom(nullptr, value.data(), 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 &&
                    value != Bytes(16));
    return value;
}
std::string token() {
    std::string s;
    constexpr char hex[] = "0123456789abcdef";
    for (auto b : random16()) {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}
std::wstring wide(const std::string &s) {
    NSH_LOCAL_CHECK(!s.empty() && s.size() <= 32767 && s.find('\0') == s.npos);
    std::wstring out(s.size(), L'\0');
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()),
                                out.data(), static_cast<int>(out.size()));
    NSH_LOCAL_CHECK(n > 0);
    out.resize(n);
    return out;
}
std::string utf8(const std::wstring &s) {
    NSH_LOCAL_CHECK(!s.empty() && s.size() <= 32767 && s.find(L'\0') == s.npos);
    std::string out(s.size() * 4, '\0');
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()),
                                out.data(), static_cast<int>(out.size()), nullptr, nullptr);
    NSH_LOCAL_CHECK(n > 0);
    out.resize(n);
    return out;
}
void authenticate(HANDLE peer, DWORD pid) {
    NSH_LOCAL_CHECK(pid && pid != GetCurrentProcessId() && GetProcessId(peer) == pid &&
                    WaitForSingleObject(peer, 0) == WAIT_TIMEOUT);
    Identity self(GetCurrentProcess()), other(peer);
    auto a = self.stats.AuthenticationId, b = other.stats.AuthenticationId;
    NSH_LOCAL_CHECK(EqualSid(self.sid(), other.sid()) && self.session == other.session &&
                    a.HighPart == b.HighPart && a.LowPart == b.LowPart &&
                    WaitForSingleObject(peer, 0) == WAIT_TIMEOUT);
}
Handle launcher(const std::string &decimal) {
    uintptr_t value = 0;
    const auto result = std::from_chars(decimal.data(), decimal.data() + decimal.size(), value);
    NSH_LOCAL_CHECK(result.ec == std::errc{} && result.ptr == decimal.data() + decimal.size() && value &&
                    std::to_string(value) == decimal);
    HANDLE h = reinterpret_cast<HANDLE>(value);
    DWORD flags = 0;
    NSH_LOCAL_CHECK(GetHandleInformation(h, &flags) && (flags & HANDLE_FLAG_INHERIT) &&
                    SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0));
    Handle parent(h);
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    NSH_LOCAL_CHECK(snapshot && Process32FirstW(snapshot.get(), &entry));
    while (entry.th32ProcessID != GetCurrentProcessId())
        NSH_LOCAL_CHECK(Process32NextW(snapshot.get(), &entry) != 0);
    authenticate(h, entry.th32ParentProcessID);
    return parent;
}
namespace {
DWORD remaining(Id limit) {
    auto t = now();
    NSH_LOCAL_CHECK(t < limit);
    return static_cast<DWORD>(std::min<Id>(limit - t, 300000));
}
} // namespace

struct PipeOperation {
    HANDLE file, peer;
    OVERLAPPED io{};
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Bytes bytes;
    DWORD count = 0, status = ERROR_SUCCESS;
    PTP_WAIT cleanup = nullptr;
    static void CALLBACK completed(PTP_CALLBACK_INSTANCE, void *context, PTP_WAIT, TP_WAIT_RESULT) {
        delete static_cast<PipeOperation *>(context);
    }
    PipeOperation(HANDLE h, HANDLE process, Bytes buffer) : file(h), peer(process), bytes(std::move(buffer)) {
        NSH_LOCAL_CHECK(bool(event));
        io.hEvent = event.get();
        cleanup = CreateThreadpoolWait(completed, this, nullptr);
        NSH_LOCAL_CHECK(cleanup != nullptr);
    }
    ~PipeOperation() { CloseThreadpoolWait(cleanup); }
    static void defer(PipeOperation *pending) noexcept {
        // ERROR_NOT_FOUND may mean completion raced us. Do not free or reuse
        // the event or kernel buffer until this operation signals in either case.
        CancelIoEx(pending->file, &pending->io);
        SetThreadpoolWait(pending->cleanup, pending->event.get(), nullptr);
    }
    [[noreturn]] void fail() const { win::fail(__FILE__, __LINE__, status); }
    [[noreturn]] void timeout() const { win::fail(__FILE__, __LINE__, ERROR_TIMEOUT); }
    bool signalled(unsigned ms) const {
        HANDLE handles[] = {event.get(), peer};
        auto wait = WaitForMultipleObjects(2, handles, FALSE, ms);
        if (wait == WAIT_TIMEOUT)
            return false;
        if (wait != WAIT_OBJECT_0)
            win::fail(__FILE__, __LINE__, wait == WAIT_FAILED ? GetLastError() : ERROR_PROCESS_ABORTED);
        return true;
    }
    pipe::State result() {
        if (GetOverlappedResult(file, &io, &count, FALSE))
            return pipe::State::Done;
        status = GetLastError();
        if (status == ERROR_IO_INCOMPLETE)
            return pipe::State::Pending;
        return status == ERROR_BROKEN_PIPE ? pipe::State::Broken : pipe::State::Failed;
    }
    pipe::State start(pipe::Action action) {
        BOOL ok;
        auto length = static_cast<DWORD>(bytes.size());
        if (action == pipe::Action::Connect)
            ok = ConnectNamedPipe(file, &io);
        else if (action == pipe::Action::Read)
            ok = ReadFile(file, bytes.data(), length, nullptr, &io);
        else
            ok = WriteFile(file, bytes.data(), length, nullptr, &io);
        // Even immediate overlapped data completions use the kernel's final count.
        if (ok)
            return action == pipe::Action::Connect ? pipe::State::Done : pipe::State::Immediate;
        status = GetLastError();
        if (status == ERROR_IO_PENDING)
            return pipe::State::Pending;
        if (action == pipe::Action::Connect && status == ERROR_PIPE_CONNECTED)
            return pipe::State::Connected;
        if (action == pipe::Action::Read && status == ERROR_BROKEN_PIPE)
            return pipe::State::Broken;
        return pipe::State::Failed;
    }
};
Link::~Link() = default;
Handle Link::copyPeer() const {
    alive();
    HANDLE h = nullptr;
    NSH_LOCAL_CHECK(DuplicateHandle(GetCurrentProcess(), peer.get(), GetCurrentProcess(), &h,
                                    0, FALSE, DUPLICATE_SAME_ACCESS));
    return Handle(h);
}
// Never stall the worker behind an operator rendering provisional output.
// Only the worker touches preview until its future is joined. Drain before Done.
void Link::notify(const Bytes &data, bool optional) const {
    alive();
    NSH_LOCAL_CHECK(tx && !data.empty() && data.size() <= maxMessage);
    if (preview) {
        if (optional && !preview->poll(0))
            return;
        preview->finish(optional ? 0 : 5000);
        preview.reset();
    }
    if (optional)
        preview = std::make_unique<Transfer>(pipe::Action::Write, tx.get(), peer.get(), data);
    else
        raw(data, now() + 5000);
}
Handle openClient(const std::wstring &name, DWORD desired) {
    if (!clientRequest(desired))
        fail(__FILE__, __LINE__, ERROR_ACCESS_DENIED);
    return Handle(CreateFileW(name.c_str(), desired, 0, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                              nullptr));
}
Link::Link(Handle process, const std::string &name, bool endpoint, Id limit, const std::atomic<bool> *stop)
    : peer(std::move(process)), pid(GetProcessId(peer.get())) {
    authenticate(peer.get(), pid);
    NSH_LOCAL_CHECK(name.size() == 32 && name.find_first_not_of("0123456789abcdef") == name.npos &&
                    name != std::string(32, '0'));
    const auto prefix = L"\\\\.\\pipe\\SalixNanshe-B02-" + wide(name);
    auto readName = prefix + (endpoint ? L"-c2s" : L"-s2c");
    auto writeName = prefix + (endpoint ? L"-s2c" : L"-c2s");
    Security sec(true);
    rx = Handle(CreateNamedPipeW(
        readName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, maxMessage,
        maxMessage, 5000, sec.attributes()));
    NSH_LOCAL_CHECK(bool(rx));
    sec.verify(rx.get());
    sec.verifyPipeAccess(rx.get());
    for (;;) {
        alive();
        remaining(limit);
        if (stop && stop->load())
            throw LocalFailure("startup stop requested");
        tx = openClient(writeName, accessMask);
        if (tx)
            break;
        NSH_LOCAL_CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
        Sleep(2);
    }
    ULONG server = 0, client = 0;
    NSH_LOCAL_CHECK(GetNamedPipeServerProcessId(tx.get(), &server) && server == pid);
    Transfer connect(pipe::Action::Connect, rx.get(), peer.get(), Bytes{});
    if (stop && stop->load())
        throw LocalFailure("startup stop requested");
    if (stop) {
        while (!connect.poll(std::min<DWORD>(20, remaining(limit)))) {
            if (stop->load())
                throw LocalFailure("startup stop requested");
        }
    }
    connect.finish(remaining(limit));
    if (stop && stop->load())
        throw LocalFailure("startup stop requested");
    NSH_LOCAL_CHECK(GetNamedPipeClientProcessId(rx.get(), &client) && client == pid);
    authenticate(peer.get(), pid);
    remaining(limit);
}
void Link::alive() const { NSH_LOCAL_CHECK(WaitForSingleObject(peer.get(), 0) == WAIT_TIMEOUT); }
void Link::arm(DWORD capacity) const {
    NSH_LOCAL_CHECK(rx && capacity && capacity <= maxMessage);
    if (!input)
        input = std::make_unique<Transfer>(pipe::Action::Read, rx.get(), peer.get(), Bytes(capacity));
}
bool Link::ready(int timeout) const {
    alive();
    NSH_LOCAL_CHECK(timeout >= 0 && timeout <= 5000);
    // Use a real outstanding read. Peek cannot distinguish a queued empty
    // record from no record, and bytes available are not a transcript End.
    arm(maxMessage);
    auto result = input->poll(static_cast<unsigned>(timeout));
    alive();
    return result;
}
void Link::raw(const Bytes &b, Id limit) const {
    alive();
    NSH_LOCAL_CHECK(tx && !b.empty() && b.size() <= maxMessage);
    limit = std::min(limit, now() + 5000);
    remaining(limit);
    Transfer write(pipe::Action::Write, tx.get(), peer.get(), b);
    write.finish(remaining(limit));
    remaining(limit);
    alive();
}
Bytes Link::message(Id limit, DWORD capacity) const {
    alive();
    remaining(limit);
    arm(capacity);
    auto read = std::move(input);
    auto data = read->read(remaining(limit), capacity);
    remaining(limit);
    alive();
    return data;
}
void Link::write(unsigned type, Id id, unsigned sequence, const Bytes &payload, Id limit) const {
    raw(pack(type, id, sequence, payload), limit);
}
Frame Link::read(Id limit, bool end, bool context) const {
    auto b = message(limit, end ? 1 : context ? maxMessage : 24 + textOverhead + maxPrompt);
    if (end) {
        NSH_LOCAL_CHECK(b.empty());
        return {};
    }
    return unpack(b);
}
void Link::finish() const {
    alive();
    NSH_LOCAL_CHECK(bool(tx));
    tx = Handle{};
}
void Link::abandon() const {
    input.reset();
    tx = Handle{};
    rx = Handle{};
}
} // namespace interop::win
