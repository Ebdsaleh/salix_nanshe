// Local Windows named-pipe diagnostic client, not a model chatbot.
// --prompt enables one-shot process-level smoke tests; interactive mode is default.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <platform/windows/WindowsNamedPipeTransport.h>

#include <iostream>
#include <string>
#include <utility>

namespace {

bool to_utf8(const std::wstring& input, std::string& output) {
    if (input.empty()) {
        output.clear();
        return true;
    }
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return false;
    std::string bytes(static_cast<std::size_t>(needed), '\0');
    const int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        input.data(), static_cast<int>(input.size()),
        bytes.data(), needed, nullptr, nullptr);
    if (written != needed) return false;
    output = std::move(bytes);
    return true;
}

int query_once(const std::wstring& pipe_name, const std::string& prompt) {
    using nanshe::platform::windows::PipeResponse;
    using nanshe::platform::windows::query_named_pipe;
    using nanshe::transport::FrameType;

    PipeResponse response{};
    if (!query_named_pipe(pipe_name, prompt, response)) {
        std::cerr << "[Nanshe DEV] Local server unavailable or request failed.\n";
        return 3;
    }
    if (response.type == FrameType::Error) {
        std::cerr << "[Nanshe DEV] Server rejected request: "
                  << response.text << '\n';
        return 4;
    }
    std::cout << "Nanshe DEV> " << response.text << '\n';
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    using nanshe::platform::windows::DefaultPipeName;

    std::wstring pipe_name = DefaultPipeName;
    bool one_shot = false;
    std::wstring wide_prompt;
    for (int i = 1; i < argc; ++i) {
        const std::wstring option(argv[i]);
        if (option == L"--prompt" && i + 1 < argc && !one_shot) {
            one_shot = true;
            wide_prompt = argv[++i];
        } else if (option == L"--pipe" && i + 1 < argc) {
            pipe_name = argv[++i];
        } else {
            std::cerr << "[Nanshe DEV] Usage: nanshe-win-client [--prompt TEXT] [--pipe LOCAL_PIPE_NAME]\n";
            return 2;
        }
    }

    if (one_shot) {
        std::string prompt;
        if (!to_utf8(wide_prompt, prompt)) {
            std::cerr << "[Nanshe DEV] Cannot encode prompt as UTF-8.\n";
            return 2;
        }
        return query_once(pipe_name, prompt);
    }

    std::cout
        << "[Nanshe DEV] Interactive named-pipe transport test (NO AI).\n"
        << "Type 'quit' or 'exit' to leave the client.\n";
    std::string prompt;
    while (true) {
        std::cout << "\nYou> " << std::flush;
        if (!std::getline(std::cin, prompt) ||
            prompt == "quit" || prompt == "exit") break;
        (void) query_once(pipe_name, prompt);
    }
    return 0;
}
