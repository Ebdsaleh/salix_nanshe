#include <engine/llama/Granite33TextChat.h>

#include <utility>

namespace nanshe::engine::llama::chat {
namespace {
constexpr std::string_view StartRole = "<|start_of_role|>";
constexpr std::string_view EndRole = "<|end_of_role|>";
constexpr std::string_view EndText = "<|end_of_text|>";

bool safe_text(std::string_view content) noexcept {
    return !content.empty() &&
           content.find('\0') == std::string_view::npos &&
           content.find("<|") == std::string_view::npos &&
           content.find("|>") == std::string_view::npos;
}

bool contains(std::string_view haystack, std::string_view needle) noexcept {
    return haystack.find(needle) != std::string_view::npos;
}
} // namespace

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

} // namespace nanshe::engine::llama::chat
