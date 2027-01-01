// Opt-in, one-process Granite -> REAL Windows named pipe -> client loopback.
// Development demonstration only: no Windows service, agents, tools or network.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <engine/llama/Llama_Engine.h>
#include <platform/windows/WindowsNamedPipeTransport.h>

#include <cstddef>
#include <future>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

class GranitePipeEngine final : public nanshe::engine::llama::Llama_Engine {
public:
    // Convert the adapter's current error-text convention into a transport
    // failure. This is a DEV seam; production needs typed generation errors.
    std::string predict_next_sequence(const std::string& prompt) override {
        const std::string answer = predict_granite_single_turn(prompt);
        if (answer.compare(0, 7, "Error: ") == 0) {
            throw std::runtime_error("Granite text-only generation rejected");
        }
        return answer;
    }
};

bool utf8(const std::wstring& wide, std::string& text) {
    if (wide.empty() ||
        wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int count = static_cast<int>(wide.size());
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), count, nullptr, 0, nullptr, nullptr);
    if (length <= 0) return false;
    std::string converted(static_cast<std::size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            wide.data(), count, converted.data(), length,
            nullptr, nullptr) != length) {
        return false;
    }
    text = std::move(converted);
    return true;
}

int no_model_contract() {
    GranitePipeEngine engine;
    if (engine.load_model_asset("")) return 1;
    bool rejected = false;
    try {
        (void) engine.predict_next_sequence("hello");
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    if (!rejected) return 2;
    engine.unload_model_asset();
    std::cout << "PASS: Granite model loopback bridge fails closed without GGUF\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--self-test-no-model") {
        return no_model_contract();
    }
    if (argc != 3) {
        std::cerr << "Usage: nanshe-model-loopback MODEL.gguf \"user prompt\"\n";
        return 2;
    }

    std::string model_path, prompt;
    if (!utf8(argv[1], model_path) || !utf8(argv[2], prompt) ||
        prompt.empty() || prompt.size() > 1024U) {
        std::cerr << "[Nanshe loopback] Invalid model path or bounded user prompt.\n";
        return 2;
    }

    GranitePipeEngine engine;
    std::cout << "[Nanshe loopback] Loading CPU-only Granite model for ONE local request.\n";
    if (!engine.load_model_asset(model_path)) {
        std::cerr << "[Nanshe loopback] GGUF model load failed.\n";
        return 3;
    }

    const std::wstring pipe_name =
        std::wstring(LR"(\\.\pipe\salix-nanshe-model-loopback-)") +
        std::to_wstring(GetCurrentProcessId());
    nanshe::platform::windows::NamedPipeServer server(engine);

    // A separate thread accepts one real Windows named-pipe connection.
    // Client response-header waiting is capped at 120 seconds for slow CPU
    // inference. Model execution itself is not cancellable at this stage.
    auto server_future = std::async(std::launch::async, [&] {
        return server.serve_once(pipe_name);
    });
    nanshe::platform::windows::PipeResponse response{};
    const bool client_ok = nanshe::platform::windows::query_named_pipe(
        pipe_name, prompt, response, 120000);
    const bool server_ok = server_future.get();
    if (!client_ok || !server_ok) {
        std::cerr << "[Nanshe loopback] Local pipe request or acknowledgment failed.\n";
        return 4;
    }
    if (response.type != nanshe::transport::FrameType::Response) {
        std::cerr << "[Nanshe loopback] Model rejected request: "
                  << response.text << '\n';
        return 5;
    }
    std::cout << "Nanshe (Granite over local Windows pipe)> "
              << response.text << '\n';
    return 0;
}
