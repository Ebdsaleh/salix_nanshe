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
// Retain event, OVERLAPPED and transfer memory until the kernel signals completion,
// including a race where CancelIoEx returns ERROR_NOT_FOUND.
struct Operation {
    OVERLAPPED io{};
    Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    Bytes bytes;
    PTP_WAIT cleanup = nullptr;
    static void CALLBACK completed(PTP_CALLBACK_INSTANCE, void *context, PTP_WAIT, TP_WAIT_RESULT) {
        delete static_cast<Operation *>(context);
    }
    Operation() {
        NSH_LOCAL_CHECK(bool(event));
        io.hEvent = event.get();
        cleanup = CreateThreadpoolWait(completed, this, nullptr);
        NSH_LOCAL_CHECK(cleanup != nullptr);
    }
    ~Operation() {
        if (cleanup)
            CloseThreadpoolWait(cleanup);
    }
};
DWORD complete(BOOL immediate, HANDLE pipe, HANDLE peer, std::unique_ptr<Operation> &op, DWORD &count,
               Id limit) {
    DWORD error = immediate ? ERROR_SUCCESS : GetLastError();
    if (error != ERROR_IO_PENDING)
        return error;
    HANDLE handles[] = {op->event.get(), peer};
    auto t = now();
    if (t >= limit ||
        WaitForMultipleObjects(2, handles, FALSE, static_cast<DWORD>(std::min<Id>(limit - t, 300000))) !=
            WAIT_OBJECT_0) {
        CancelIoEx(pipe, &op->io);
        auto pending = op.release();
        SetThreadpoolWait(pending->cleanup, pending->event.get(), nullptr);
        NSH_LOCAL_CHECK(false);
    }
    return GetOverlappedResult(pipe, &op->io, &count, FALSE) ? ERROR_SUCCESS : GetLastError();
}
} // namespace
Link::Link(Handle process, const std::string &name, bool endpoint, Id limit)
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
    for (;;) {
        alive();
        remaining(limit);
        tx = Handle(CreateFileW(writeName.c_str(), accessMask, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                nullptr));
        if (tx)
            break;
        NSH_LOCAL_CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
        Sleep(2);
    }
    ULONG server = 0, client = 0;
    NSH_LOCAL_CHECK(GetNamedPipeServerProcessId(tx.get(), &server) && server == pid);
    auto op = std::make_unique<Operation>();
    DWORD bytes = 0;
    auto rc = complete(ConnectNamedPipe(rx.get(), &op->io), rx.get(), peer.get(), op, bytes, limit);
    NSH_LOCAL_CHECK((rc == ERROR_SUCCESS || rc == ERROR_PIPE_CONNECTED) &&
                    GetNamedPipeClientProcessId(rx.get(), &client) && client == pid);
    authenticate(peer.get(), pid);
    remaining(limit);
}
void Link::alive() const { NSH_LOCAL_CHECK(WaitForSingleObject(peer.get(), 0) == WAIT_TIMEOUT); }
bool Link::ready(int timeout) const {
    const auto until = now() + timeout;
    for (;;) {
        alive();
        DWORD available = 0;
        if (!PeekNamedPipe(rx.get(), nullptr, 0, nullptr, &available, nullptr)) {
            NSH_LOCAL_CHECK(GetLastError() == ERROR_BROKEN_PIPE);
            return true; // read still has to confirm the direction actually closed
        }
        if (available)
            return true;
        if (now() >= until)
            return false;
        Sleep(1);
    }
}
void Link::raw(const Bytes &b, Id limit) const {
    alive();
    NSH_LOCAL_CHECK(tx && !b.empty() && b.size() <= maxMessage);
    limit = std::min(limit, now() + 5000);
    remaining(limit);
    auto op = std::make_unique<Operation>();
    op->bytes = b;
    DWORD n = 0;
    auto rc = complete(WriteFile(tx.get(), op->bytes.data(), static_cast<DWORD>(b.size()), &n, &op->io),
                       tx.get(), peer.get(), op, n, limit);
    NSH_LOCAL_CHECK(rc == ERROR_SUCCESS && n == b.size());
    remaining(limit);
    alive();
}
Bytes Link::message(Id limit, DWORD capacity) const {
    alive();
    remaining(limit);
    NSH_LOCAL_CHECK(capacity && capacity <= maxMessage);
    auto op = std::make_unique<Operation>();
    op->bytes.resize(capacity);
    DWORD n = 0;
    auto rc = complete(ReadFile(rx.get(), op->bytes.data(), capacity, &n, &op->io), rx.get(), peer.get(), op,
                       n, limit);
    remaining(limit);
    alive();
    if (rc == ERROR_BROKEN_PIPE && !n)
        return {};
    NSH_LOCAL_CHECK(rc == ERROR_SUCCESS && n && n <= capacity); // includes rejection of ERROR_MORE_DATA
    op->bytes.resize(n);
    return std::move(op->bytes);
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
    tx = Handle{};
    rx = Handle{};
}
} // namespace interop::win
