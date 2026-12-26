#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <sddl.h>

#include <platform/windows/WindowsNamedPipeTransport.h>
#include <core/PromptRequestProcessor.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>

#pragma comment(lib, "advapi32.lib")

namespace nanshe::platform::windows {
namespace {
using nanshe::transport::FrameBytes;
using nanshe::transport::FrameHeader;
using nanshe::transport::FrameStatus;
using nanshe::transport::FrameType;
using nanshe::transport::HeaderBytes;
using nanshe::transport::MaxPromptBytes;
using nanshe::transport::MaxResponseBytes;
using nanshe::transport::decode_header;
using nanshe::transport::encode_header;

constexpr DWORD IoTimeoutMs = 5000;
constexpr wchar_t PipePrefix[] = LR"(\\.\pipe\salix-nanshe-)";

class Handle {
public:
    explicit Handle(HANDLE handle = INVALID_HANDLE_VALUE) noexcept : handle_(handle) {}
    ~Handle() { if (valid()) CloseHandle(handle_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const noexcept { return handle_; }
    bool valid() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }
private:
    HANDLE handle_;
};

bool local_nanshe_name(const std::wstring& name) {
    return name.size() > (sizeof(PipePrefix) / sizeof(wchar_t)) - 1 &&
           name.compare(0, (sizeof(PipePrefix) / sizeof(wchar_t)) - 1, PipePrefix) == 0 &&
           name.find_first_of(L"/\\", (sizeof(PipePrefix) / sizeof(wchar_t)) - 1)
               == std::wstring::npos;
}

bool current_user_security(PSECURITY_DESCRIPTOR& descriptor) {
    descriptor = nullptr;
    HANDLE token_raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token_raw)) return false;
    Handle token(token_raw);

    DWORD required = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &required);
    if (required == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;
    std::vector<std::uint8_t> storage(required);
    if (!GetTokenInformation(token.get(), TokenUser, storage.data(), required, &required)) {
        return false;
    }
    const auto* user = reinterpret_cast<const TOKEN_USER*>(storage.data());
    LPWSTR sid_text = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sid_text)) return false;
    const std::wstring sddl = std::wstring(L"D:P(A;;GA;;;") + sid_text + L")";
    LocalFree(sid_text);
    return ConvertStringSecurityDescriptorToSecurityDescriptorW(
               sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) != FALSE;
}

// Each individual overlapped operation has its own completion event and deadline.
// On timeout, cancellation is drained before the stack OVERLAPPED goes out of scope.
bool transfer(HANDLE pipe, bool writing, void* data, DWORD count, DWORD& done,
              DWORD timeout_ms = IoTimeoutMs) {
    done = 0;
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) return false;
    OVERLAPPED operation{};
    operation.hEvent = event.get();

    BOOL ok = writing
        ? WriteFile(pipe, data, count, &done, &operation)
        : ReadFile(pipe, data, count, &done, &operation);
    if (ok) return done != 0;
    if (GetLastError() != ERROR_IO_PENDING) return false;

    const DWORD outcome = WaitForSingleObject(event.get(), timeout_ms);
    if (outcome != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &operation);
        DWORD ignored = 0;
        GetOverlappedResult(pipe, &operation, &ignored, TRUE);
        return false;
    }
    return GetOverlappedResult(pipe, &operation, &done, FALSE) != FALSE && done != 0;
}

bool transfer_exact(HANDLE pipe, bool writing, void* data, std::size_t size,
                    DWORD timeout_ms = IoTimeoutMs) {
    auto* buffer = static_cast<std::uint8_t*>(data);
    std::size_t offset = 0;
    const ULONGLONG deadline = GetTickCount64() + timeout_ms;

    while (offset < size) {
        if (GetTickCount64() >= deadline) return false;
        const auto remaining = static_cast<DWORD>(
            std::min<std::size_t>(size - offset, 4096));
        DWORD done = 0;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const DWORD remaining_time = static_cast<DWORD>(deadline - now);
        if (!transfer(pipe, writing, buffer + offset, remaining, done,
                      remaining_time)) return false;
        offset += done;
    }
    return true;
}

bool connect_once(HANDLE pipe) {
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) return false;
    OVERLAPPED operation{};
    operation.hEvent = event.get();

    if (ConnectNamedPipe(pipe, &operation)) return true;
    const DWORD error = GetLastError();
    if (error == ERROR_PIPE_CONNECTED) return true;
    if (error != ERROR_IO_PENDING) return false;

    const DWORD outcome = WaitForSingleObject(event.get(), IoTimeoutMs);
    if (outcome != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &operation);
        DWORD ignored = 0;
        GetOverlappedResult(pipe, &operation, &ignored, TRUE);
        return false;
    }
    DWORD connected_bytes = 0;
    return GetOverlappedResult(pipe, &operation, &connected_bytes, FALSE) != FALSE;
}

bool send_frame(HANDLE pipe, FrameType type, const std::string& text) {
    if (text.size() > MaxResponseBytes) return false;
    FrameBytes header{};
    if (!encode_header(type, static_cast<std::uint32_t>(text.size()), header)) {
        return false;
    }
    if (!transfer_exact(pipe, true, header.data(), header.size())) return false;
    return text.empty() || transfer_exact(
        pipe, true, const_cast<char*>(text.data()), text.size());
}

} // namespace

bool NamedPipeServer::serve_once(const std::wstring& name) const {
    if (!local_nanshe_name(name)) return false;

    PSECURITY_DESCRIPTOR security = nullptr;
    if (!current_user_security(security)) return false;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), security, FALSE};

    // Reject remote named-pipe clients and disallow an existing same-name instance.
    Handle pipe(CreateNamedPipeW(
        name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
        FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, 65536, 65536, 0, &attributes));
    LocalFree(security);
    if (!pipe.valid() || !connect_once(pipe.get())) return false;

    FrameBytes incoming{};
    if (!transfer_exact(pipe.get(), false, incoming.data(), incoming.size())) {
        DisconnectNamedPipe(pipe.get());
        return false;
    }
    FrameHeader header{};
    if (decode_header(incoming, FrameType::Prompt, header) != FrameStatus::Ok) {
        const bool sent = send_frame(pipe.get(), FrameType::Error, "Invalid request frame");
        std::uint8_t ack = 0;
        const bool confirmed = sent &&
            transfer_exact(pipe.get(), false, &ack, 1) && ack == 0x06;
        DisconnectNamedPipe(pipe.get());
        return confirmed;
    }

    std::string prompt(header.length, '\0');
    if (!prompt.empty() &&
        !transfer_exact(pipe.get(), false, prompt.data(), prompt.size())) {
        DisconnectNamedPipe(pipe.get());
        return false;
    }
    nanshe::core::PromptRequestProcessor processor(engine_, MaxPromptBytes);
    const auto result = processor.process(prompt);
    FrameType type = FrameType::Response;
    std::string reply = result.text;
    if (result.status != nanshe::core::PromptStatus::Ok) {
        type = FrameType::Error;
        reply = "Request could not be processed";
    }
    if (reply.size() > MaxResponseBytes) {
        type = FrameType::Error;
        reply = "Response exceeds maximum size";
    }

    const bool sent = send_frame(pipe.get(), type, reply);
    // The client acknowledges consuming the complete response before disconnect.
    // Avoid unbounded FlushFileBuffers waits on an unresponsive pipe reader.
    std::uint8_t ack = 0;
    const bool confirmed = sent &&
        transfer_exact(pipe.get(), false, &ack, 1) && ack == 0x06;
    DisconnectNamedPipe(pipe.get());
    return confirmed;
}

bool query_named_pipe(const std::wstring& name, const std::string& prompt,
                      PipeResponse& response, std::uint32_t response_timeout_ms) {
    // Only the first response header wait can be longer for CPU inference.
    // All frame writes and body reads retain the short I/O deadline.
    if (!local_nanshe_name(name) || prompt.size() > MaxPromptBytes ||
        response_timeout_ms == 0 || response_timeout_ms > 120000) return false;

    const ULONGLONG deadline = GetTickCount64() + IoTimeoutMs;
    HANDLE raw = INVALID_HANDLE_VALUE;
    do {
        raw = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE,
                          0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (raw != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_PIPE_BUSY && error != ERROR_FILE_NOT_FOUND) return false;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    Handle pipe(raw);
    if (!pipe.valid()) return false;

    FrameBytes header{};
    if (!encode_header(FrameType::Prompt, static_cast<std::uint32_t>(prompt.size()),
                       header)) return false;
    if (!transfer_exact(pipe.get(), true, header.data(), header.size())) return false;
    if (!prompt.empty() &&
        !transfer_exact(pipe.get(), true, const_cast<char*>(prompt.data()),
                        prompt.size())) return false;

    FrameBytes incoming{};
    if (!transfer_exact(pipe.get(), false, incoming.data(), incoming.size(),
                        response_timeout_ms)) return false;

    FrameHeader info{};
    auto status = decode_header(incoming, FrameType::Response, info);
    if (status != FrameStatus::Ok) {
        status = decode_header(incoming, FrameType::Error, info);
    }
    if (status != FrameStatus::Ok) return false;

    std::string text(info.length, '\0');
    if (!text.empty() &&
        !transfer_exact(pipe.get(), false, text.data(), text.size())) return false;
    std::uint8_t ack = 0x06;
    if (!transfer_exact(pipe.get(), true, &ack, 1)) {
        return false;
    }
    response.type = info.type;
    response.text = std::move(text);
    return true;
}

} // namespace nanshe::platform::windows
