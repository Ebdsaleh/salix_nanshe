// Genuine two-process Windows smoke check (no llama.cpp or model required).
// Launches the actual DEV server and CLI executables, exercises the transport,
// then verifies both children exit. All child processes are bounded and cleaned.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

class Handle final {
public:
    explicit Handle(HANDLE h = nullptr) : h_(h) {}
    ~Handle() { close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return h_; }
    void close() {
        if (h_ != nullptr && h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = nullptr;
    }
private:
    HANDLE h_;
};

class Child final {
public:
    Child() = default;
    ~Child() {
        if (process_.valid() &&
            WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT) {
            TerminateProcess(process_.get(), 0xee);
            WaitForSingleObject(process_.get(), 2000);
        }
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    bool spawn(const std::wstring& executable, const std::wstring& arguments,
               bool inherit_handles, STARTUPINFOW& startup) {
        std::wstring command = L"\"" + executable + L"\" " + arguments;
        std::vector<wchar_t> mutable_command(command.begin(), command.end());
        mutable_command.push_back(L'\0');
        PROCESS_INFORMATION details{};
        if (!CreateProcessW(executable.c_str(), mutable_command.data(),
                            nullptr, nullptr, inherit_handles ? TRUE : FALSE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &startup, &details)) {
            return false;
        }
        process_ = Handle(details.hProcess);
        thread_ = Handle(details.hThread);
        return true;
    }

    bool exit_code(DWORD timeout_ms, DWORD& exit_code_out) const {
        if (!process_.valid() ||
            WaitForSingleObject(process_.get(), timeout_ms) != WAIT_OBJECT_0) {
            return false;
        }
        return GetExitCodeProcess(process_.get(), &exit_code_out) != FALSE;
    }

private:
    // Handles are stored via moving ownership at spawn below; no shared child.
    struct Holder final {
        HANDLE raw = nullptr;
        Holder() = default;
        explicit Holder(HANDLE h) : raw(h) {}
        ~Holder() { if (raw) CloseHandle(raw); }
        bool valid() const { return raw && raw != INVALID_HANDLE_VALUE; }
        HANDLE get() const { return raw; }
        Holder& operator=(Holder&& rhs) noexcept {
            if (this != &rhs) {
                if (raw) CloseHandle(raw);
                raw = rhs.raw;
                rhs.raw = nullptr;
            }
            return *this;
        }
        Holder(const Holder&) = delete;
        Holder& operator=(const Holder&) = delete;
    };
    Holder process_{};
    Holder thread_{};
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::string collect(HANDLE reader) {
    std::string result;
    std::array<char, 1024> buffer{};
    DWORD n = 0;
    while (ReadFile(reader, buffer.data(), static_cast<DWORD>(buffer.size()),
                    &n, nullptr) && n > 0) {
        result.append(buffer.data(), n);
        if (result.size() > 4096) break;
    }
    return result;
}

void test(const std::wstring& server_exe, const std::wstring& client_exe,
          const std::wstring& scenario) {
    const std::wstring pipe_name = std::wstring(LR"(\\.\pipe\salix-nanshe-e2e-)") +
                                   std::to_wstring(GetCurrentProcessId()) +
                                   L"-" + scenario;
    STARTUPINFOW server_startup{};
    server_startup.cb = sizeof(server_startup);
    Child server;
    require(server.spawn(server_exe, L"--once --pipe \"" + pipe_name + L"\"",
                         false, server_startup), "could not launch DEV server");

    SECURITY_ATTRIBUTES attrs{sizeof(attrs), nullptr, TRUE};
    HANDLE read_raw = nullptr;
    HANDLE write_raw = nullptr;
    require(CreatePipe(&read_raw, &write_raw, &attrs, 0) != FALSE,
            "could not create stdout capture pipe");
    Handle reader(read_raw);
    Handle writer(write_raw);
    require(SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0) != FALSE,
            "capture reader could not be made non-inheritable");
    Handle nul(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &attrs, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    require(nul.get() != INVALID_HANDLE_VALUE, "could not open NUL");

    STARTUPINFOW client_startup{};
    client_startup.cb = sizeof(client_startup);
    client_startup.dwFlags = STARTF_USESTDHANDLES;
    client_startup.hStdInput = nul.get();
    client_startup.hStdOutput = writer.get();
    client_startup.hStdError = writer.get();

    const std::wstring prompt = scenario == L"empty" ? L"" :
                                scenario == L"unicode" ? L"caf\u00e9" : L"hello";
    const std::wstring arguments = L"--pipe \"" + pipe_name + L"\" --prompt \"" +
                                   prompt + L"\"";
    Child client;
    require(client.spawn(client_exe, arguments, true, client_startup),
            "could not launch DEV client");
    writer.close();
    nul.close();

    DWORD client_result = 0xffffffff;
    DWORD server_result = 0xffffffff;
    require(client.exit_code(12000, client_result),
            "DEV client did not terminate within the deadline");
    const auto output = collect(reader.get());
    require(server.exit_code(12000, server_result),
            "DEV server did not terminate within the deadline");
    require(server_result == 0, "DEV server one-shot exit code was nonzero");

    if (scenario == L"empty") {
        require(client_result == 4, "empty prompt did not fail distinctly");
        require(output.find("Server rejected request") != std::string::npos,
                "empty prompt rejection missing");
    } else {
        require(client_result == 0, "DEV client exit code was nonzero");
        require(output.find("DEV ECHO (NOT AI): ") != std::string::npos,
                "DEV-only response marker missing");
        if (scenario == L"unicode") {
            require(output.find("caf\xC3\xA9") != std::string::npos,
                    "UTF-8 prompt did not roundtrip between processes");
        } else {
            require(output.find("hello") != std::string::npos,
                    "echo response payload missing");
        }
    }
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4) {
        std::cerr << "Usage: process-test SERVER CLIENT echo|empty|unicode\n";
        return 2;
    }
    try {
        const std::wstring scenario(argv[3]);
        if (scenario != L"echo" && scenario != L"empty" && scenario != L"unicode") {
            throw std::invalid_argument("unexpected process scenario");
        }
        test(argv[1], argv[2], scenario);
        std::cout << "PASS: Windows DEV process " << std::string(scenario.begin(), scenario.end()) << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: Windows DEV process: " << error.what() << '\n';
        return 1;
    }
}
