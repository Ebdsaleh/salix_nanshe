// Optional local GGUF single-turn CPU probe. Not a persistent chatbot or agent.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <engine/llama/Llama_Engine.h>
#include <engine/llama/Granite33TextChat.h>
#include <llama.h>

#include <cstddef>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <core/ConversationHistory.h>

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

int no_model_granite_template_test() {
    namespace fmt = nanshe::engine::llama::chat;
    const std::string system(fmt::DefaultSystem);
    const std::string user("Hello");
    std::string expected;
    if (!fmt::format_single_user_turn(system, user, expected)) return 1;
    const llama_chat_message messages[2] = {
        {"system", system.c_str()}, {"user", user.c_str()}
    };
    const int32_t size = llama_chat_apply_template(
        "granite", messages, 2, true, nullptr, 0);
    if (size <= 0 || static_cast<std::size_t>(size) != expected.size()) return 2;
    std::string formatted(static_cast<std::size_t>(size), '\0');
    const int32_t count = llama_chat_apply_template(
        "granite", messages, 2, true, formatted.data(), size);
    if (count != size || formatted != expected) return 3;
    if (llama_chat_apply_template("unknown-profile", messages, 2,
                                 true, nullptr, 0) >= 0) return 4;
    std::cout << "PASS: text-only Granite formatting matches pinned llama.cpp builtin\n";
    return 0;
}


int no_model_granite_history_template_test() {
    namespace fmt = nanshe::engine::llama::chat;
    using H = nanshe::core::ConversationHistory;
    const std::string system(fmt::DefaultSystem);
    const std::string user1("Remember orange");
    const std::string reply1("I will remember orange");
    const std::string user2("What color?");
    const std::vector<H::Message> turns{
        {H::Role::User, user1}, {H::Role::Assistant, reply1},
        {H::Role::User, user2}
    };
    std::string expected;
    if (!fmt::format_history(system, turns, expected)) return 1;
    const llama_chat_message messages[4] = {
        {"system", system.c_str()}, {"user", user1.c_str()},
        {"assistant", reply1.c_str()}, {"user", user2.c_str()}
    };
    const int32_t needed = llama_chat_apply_template(
        "granite", messages, 4, true, nullptr, 0);
    if (needed <= 0 || static_cast<std::size_t>(needed) != expected.size())
        return 2;
    std::string reference(static_cast<std::size_t>(needed), '\0');
    const int32_t written = llama_chat_apply_template(
        "granite", messages, 4, true, reference.data(), needed);
    if (written != needed || reference != expected) return 3;
    std::cout << "PASS: multi-turn Granite encoding equals pinned builtin\n";
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--self-test-no-model") {
        return no_model_self_test();
    }
    if (argc == 2 && std::wstring(argv[1]) == L"--self-test-granite-template") {
        return no_model_granite_template_test();
    }
    if (argc == 2 && std::wstring(argv[1]) ==
        L"--self-test-granite-history-template") {
        return no_model_granite_history_template_test();
    }
    const bool chat_mode = argc == 4 && std::wstring(argv[1]) == L"--chat";
    if (!chat_mode && argc != 3) {
        std::cerr << "Usage: nanshe-model-probe [--chat] MODEL.gguf \"single turn prompt\"\n";
        std::cerr << "CPU-only raw or restricted Granite chat; NO tools or persistent session.\n";
        return 2;
    }

    const int model_arg = chat_mode ? 2 : 1;
    const int prompt_arg = chat_mode ? 3 : 2;
    std::string model_path;
    std::string prompt;
    if (!utf8(argv[model_arg], model_path) || !utf8(argv[prompt_arg], prompt) ||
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
    const std::string answer = chat_mode ?
        engine.predict_granite_single_turn(prompt) :
        engine.predict_next_sequence(prompt);
    if (answer.compare(0, 7, "Error: ") == 0) {
        std::cerr << "[Nanshe model] " << answer << '\n';
        return 4;
    }
    std::cout << (chat_mode ? "Nanshe (Granite 3.3 text-only chat)> " :
                              "Nanshe (raw model completion)> ")
              << answer << '\n';
    return 0;
}
