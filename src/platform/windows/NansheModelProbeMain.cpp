// Optional local GGUF single-turn CPU probe. Not a persistent chatbot or agent.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <engine/llama/Llama_Engine.h>

#include <cstddef>
#include <iostream>
#include <limits>
#include <string>
#include <utility>

namespace {

bool utf8(const std::wstring& wide, std::string& output) {
    if (wide.empty()) {
        output.clear();
        return true;
    }
    if (wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int length = static_cast<int>(wide.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return false;
    std::string encoded(static_cast<std::size_t>(bytes), '\0');
    const int converted = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        wide.data(), length, encoded.data(), bytes, nullptr, nullptr);
    if (converted != bytes) return false;
    output = std::move(encoded);
    return true;
}

int no_model_self_test() {
    nanshe::engine::llama::Llama_Engine engine;
    if (engine.load_model_asset("")) return 1;
    if (engine.get_memory_footprint() != 0U) return 2;
    if (engine.predict_next_sequence("hello") != "Error: Engine not ready.") {
        return 3;
    }
    engine.clear_compute_state();
    engine.unload_model_asset();
    std::cout << "PASS: llama adapter unavailable-model contract (NO inference)\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--self-test-no-model") {
        return no_model_self_test();
    }
    if (argc != 3) {
        std::cerr << "Usage: nanshe-model-probe MODEL.gguf \"single turn prompt\"\n";
        std::cerr << "This is a CPU-only raw-completion probe, NOT a secure chatbot.\n";
        return 2;
    }

    std::string model_path;
    std::string prompt;
    if (!utf8(argv[1], model_path) || !utf8(argv[2], prompt) ||
        model_path.empty() || prompt.empty() || prompt.size() > 1024U) {
        std::cerr << "[Nanshe model] Invalid UTF-8 path or prompt length (1..1024 bytes).\n";
        return 2;
    }

    nanshe::engine::llama::Llama_Engine engine;
    std::cout << "[Nanshe model] Local CPU-only GGUF single-turn probe.\n";
    if (!engine.load_model_asset(model_path)) {
        std::cerr << "[Nanshe model] Cannot open GGUF model.\n";
        return 3;
    }
    const std::string answer = engine.predict_next_sequence(prompt);
    if (answer.compare(0, 7, "Error: ") == 0) {
        std::cerr << "[Nanshe model] " << answer << '\n';
        return 4;
    }
    std::cout << "Nanshe (raw model completion)> " << answer << '\n';
    return 0;
}
