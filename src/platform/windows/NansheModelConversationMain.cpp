// Foreground supervised Granite console: one actual InferenceWorker.
// Does not install a service, open a listener, execute tools or save chats.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <core/InferenceWorker.h>
#include <engine/llama/GraniteConversationEngine.h>

#include <cstddef>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace {
bool to_utf8(const std::wstring& wide, std::string& out) {
    if (wide.empty() ||
        wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return false;
    const int length = static_cast<int>(wide.size());
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), length, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return false;
    std::string text(static_cast<std::size_t>(n), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            wide.data(), length, text.data(), n, nullptr, nullptr) != n)
        return false;
    out = std::move(text);
    return true;
}
const char* failure_label(nanshe::core::InferenceFailureCode code) noexcept {
    using Code = nanshe::core::InferenceFailureCode;
    switch (code) {
    case Code::InvalidInput: return "invalid-input";
    case Code::ModelUnavailable: return "model-unavailable";
    case Code::FormatRejected: return "format-rejected";
    case Code::ContextLimit: return "context-limit";
    case Code::BackendError: return "backend-error";
    case Code::EmptyOutput: return "empty-output";
    case Code::UnsafeOutput: return "unsafe-output";
    case Code::OutputTooLarge: return "output-too-large";
    case Code::None: return "unspecified";
    }
    return "unknown";
}
int missing_model_test() {
    auto engine =
        std::make_unique<nanshe::engine::llama::GraniteConversationEngine>();
    if (engine->load_model_asset("")) return 1;
    nanshe::core::InferenceWorker worker(std::move(engine), 1, 1024);
    const auto first = worker.submit("hello");
    if (first.status !=
            nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted ||
        first.result.get().code !=
            nanshe::core::InferenceWorker::ResultCode::Failed) return 2;
    const auto next = worker.submit("again");
    if (next.status !=
            nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted ||
        next.result.get().code !=
            nanshe::core::InferenceWorker::ResultCode::Failed) return 3;
    worker.stop_and_join(
        nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending);
    std::cout << "PASS: no-model worker fails closed across turns\n";
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--self-test-no-model")
        return missing_model_test();
    if (argc != 2) {
        std::cerr << "Usage: nanshe-model-conversation MODEL.gguf\n";
        std::cerr << "Local CPU conversation; type /exit to quit.\n";
        return 2;
    }
    std::string path;
    if (!to_utf8(argv[1], path)) {
        std::cerr << "[Nanshe] Invalid Unicode model path.\n";
        return 2;
    }
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    auto engine =
        std::make_unique<nanshe::engine::llama::GraniteConversationEngine>();
    std::cout << "[Nanshe] Loading local CPU Granite 3.3 GGUF.\n";
    if (!engine->load_model_asset(path)) {
        std::cerr << "[Nanshe] GGUF model load failed.\n";
        return 3;
    }
    nanshe::core::InferenceWorker worker(std::move(engine), 1, 1024);
    std::cout << "[Nanshe] Up to four recent conversation pairs in memory.\n"
              << "[Nanshe] No disk memory, tools or in-flight cancellation.\n"
              << "[Nanshe] Type /exit to finish.\n";
    for (;;) {
        std::cout << "You> " << std::flush;
        char input[1026]{};
        std::cin.getline(input, sizeof(input));
        if (std::cin.fail() && !std::cin.eof()) {
            std::cin.clear();
            std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            std::cerr << "[Nanshe] Line exceeds bounded input buffer.\n";
            continue;
        }
        if (std::cin.eof() && std::cin.gcount() == 0) break;
        const std::string prompt(input);
        if (prompt == "/quit" || prompt == "/exit") break;
        if (prompt.empty() || prompt.size() > 1024) {
            std::cerr << "[Nanshe] Enter 1..1024 UTF-8 bytes.\n";
            if (std::cin.eof()) break;
            continue;
        }
        const auto ticket = worker.submit(prompt);
        if (ticket.status !=
            nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted) {
            std::cerr << "[Nanshe] Request rejected at worker admission.\n";
            if (std::cin.eof()) break;
            continue;
        }
        // An actual model call is not interruptible: do not misrepresent
        // pipe-response timeouts as compute cancellation.
        const auto answer = ticket.result.get();
        if (answer.code ==
            nanshe::core::InferenceWorker::ResultCode::Completed) {
            std::cout << "Nanshe> " << answer.text << '\n';
        } else {
            std::cerr << "[Nanshe] Generation failed (" <<
                failure_label(answer.failure) <<
                "); prior context restored.\n";
        }
        if (std::cin.eof()) break;
    }
    worker.stop_and_join(
        nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending);
    return 0;
}
