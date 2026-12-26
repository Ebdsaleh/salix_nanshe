#include <engine/llama/Granite33TextChat.h>

#include <utility>

namespace nanshe::engine::llama::chat {
namespace {
constexpr std::string_view StartRole = "<|start_of_role|>";
constexpr std::string_view EndRole = "<|end_of_role|>";
constexpr std::string_view EndText = "<|end_of_text|>";

bool safe_text(std::string_view content) noexcept {
    return safe_literal_text(content);
}

bool contains(std::string_view haystack, std::string_view needle) noexcept {
    return haystack.find(needle) != std::string_view::npos;
}
} // namespace


bool safe_literal_text(std::string_view content) noexcept {
    // The pinned Granite vocabulary includes role, FIM and structured
    // control tokens. Refuse prefixes that could be parsed as specials,
    // even when an attacker omits the closing delimiter. Plain '<' and
    // C++ templates remain literal user/model text.
    if (content.empty() ||
        content.find('\0') != std::string_view::npos) return false;
    constexpr const char* prefixes[] = {
        "<|", "<fim_", "<gh_", "<issue_", "<commit_",
        "<jupyter_", "<filename", "<empty_output", "<reponame"
    };
    for (const char* prefix : prefixes) {
        if (content.find(prefix) != std::string_view::npos) return false;
    }
    return true;
}

bool supports_granite33_text_profile(
    std::string_view architecture,
    std::string_view basename,
    std::string_view model_chat_template) noexcept {
    // No generic auto-detection: the pinned helper is NOT a Jinja renderer.
    // This limited profile deliberately excludes tool-call variants.
    return architecture == "granite" && basename == "granite-3.3" &&
           contains(model_chat_template, StartRole) &&
           contains(model_chat_template, EndRole) &&
           contains(model_chat_template, EndText) &&
           contains(model_chat_template, "system") &&
           contains(model_chat_template, "user") &&
           contains(model_chat_template, "assistant");
}

bool format_single_user_turn(
    std::string_view system,
    std::string_view user,
    std::string& result) {
    if (system.size() > MaxSystemBytes || user.size() > MaxUserBytes ||
        !safe_text(system) || !safe_text(user)) {
        return false;
    }
    const std::size_t expected =
        StartRole.size() * 3 + EndRole.size() * 3 +
        EndText.size() * 2 + system.size() + user.size() +
        sizeof("system") - 1 + sizeof("user") - 1 +
        sizeof("assistant") - 1 + 2; // LF after completed messages
    if (expected > MaxFormattedBytes) return false;

    std::string formatted;
    formatted.reserve(expected);
    formatted.append(StartRole.data(), StartRole.size());
    formatted += "system";
    formatted.append(EndRole.data(), EndRole.size());
    formatted.append(system.data(), system.size());
    formatted.append(EndText.data(), EndText.size());
    formatted += '\n';

    formatted.append(StartRole.data(), StartRole.size());
    formatted += "user";
    formatted.append(EndRole.data(), EndRole.size());
    formatted.append(user.data(), user.size());
    formatted.append(EndText.data(), EndText.size());
    formatted += '\n';

    formatted.append(StartRole.data(), StartRole.size());
    formatted += "assistant";
    formatted.append(EndRole.data(), EndRole.size());

    if (formatted.size() != expected) return false;
    result = std::move(formatted);
    return true;
}


bool format_stage_turn(
    std::string_view system,
    std::string_view user,
    std::string& result) {
    if (system.empty() || user.empty() || system.size() > MaxSystemBytes ||
        user.size() > MaxStageUserBytes || !safe_text(system) || !safe_text(user)) {
        return false;
    }
    std::string formatted;
    formatted.reserve(system.size() + user.size() + 96);
    const auto append_message = [&formatted](std::string_view role, std::string_view text) {
        formatted.append(StartRole.data(), StartRole.size());
        formatted.append(role.data(), role.size());
        formatted.append(EndRole.data(), EndRole.size());
        formatted.append(text.data(), text.size());
        formatted.append(EndText.data(), EndText.size());
        formatted += '\n';
    };
    append_message("system", system);
    append_message("user", user);
    formatted.append(StartRole.data(), StartRole.size());
    formatted += "assistant";
    formatted.append(EndRole.data(), EndRole.size());
    if (formatted.size() > MaxHistoryFormattedBytes) return false;
    result = std::move(formatted);
    return true;
}

bool format_history(
    std::string_view system,
    const std::vector<nanshe::core::ConversationHistory::Message>& turns,
    std::string& result) {
    using Role = nanshe::core::ConversationHistory::Role;
    if (system.empty() || system.size() > MaxSystemBytes ||
        !safe_text(system) || turns.empty() || turns.size() > 33 ||
        turns.size() % 2 == 0) return false;

    // Never promote arbitrary model/user text into formatting/control tokens.
    std::string formatted;
    formatted.reserve(MaxHistoryFormattedBytes);
    const auto append_message = [&formatted](
        std::string_view role, std::string_view text) {
        formatted.append(StartRole.data(), StartRole.size());
        formatted.append(role.data(), role.size());
        formatted.append(EndRole.data(), EndRole.size());
        formatted.append(text.data(), text.size());
        formatted.append(EndText.data(), EndText.size());
        formatted += '\n';
    };
    append_message("system", system);
    for (std::size_t i = 0; i < turns.size(); ++i) {
        const auto required = (i % 2 == 0) ? Role::User : Role::Assistant;
        const auto& message = turns[i];
        if (message.role != required || message.text.size() > MaxUserBytes ||
            !safe_text(message.text)) return false;
        append_message(required == Role::User ? "user" : "assistant",
                       message.text);
        if (formatted.size() > MaxHistoryFormattedBytes) return false;
    }
    formatted.append(StartRole.data(), StartRole.size());
    formatted += "assistant";
    formatted.append(EndRole.data(), EndRole.size());
    if (formatted.size() > MaxHistoryFormattedBytes) return false;
    result = std::move(formatted);
    return true;
}

} // namespace nanshe::engine::llama::chat
