#include <engine/llama/Granite33TextChat.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace profile = nanshe::engine::llama::chat;
constexpr const char* ValidTemplate =
    "{%- for message in messages %}{{ '<|start_of_role|>' + "
    "message['role'] + '<|end_of_role|>' + message['content'] + "
    "'<|end_of_text|>\\n' }}{%- endfor %}system user assistant";

void require(bool ok, const char* error) {
    if (!ok) throw std::runtime_error(error);
}

void test(const std::string& name) {
    std::string output = "unchanged";
    const std::string prefix = "<|start_of_role|>system<|end_of_role|>S"
                               "<|end_of_text|>\n"
                               "<|start_of_role|>user<|end_of_role|>";
    const std::string suffix = "<|end_of_text|>\n"
                               "<|start_of_role|>assistant<|end_of_role|>";

    if (name == "simple") {
        require(profile::format_single_user_turn("S", "Hello", output), "valid text rejected");
        require(output == prefix + "Hello" + suffix, "wire formatting incorrect");
    } else if (name == "multiline") {
        require(profile::format_single_user_turn("S", "line1\nline2", output), "multiline rejected");
        require(output == prefix + "line1\nline2" + suffix, "multiline content changed");
    } else if (name == "utf8") {
        require(profile::format_single_user_turn("S", "caf\xC3\xA9", output), "UTF8 rejected");
        require(output == prefix + "caf\xC3\xA9" + suffix, "UTF8 was transformed");
    } else if (name == "user_empty") {
        require(!profile::format_single_user_turn("S", "", output), "empty user accepted");
        require(output == "unchanged", "error modified result");
    } else if (name == "user_oversize") {
        require(!profile::format_single_user_turn("S",
            std::string(profile::MaxUserBytes + 1, 'x'), output), "oversize accepted");
        require(output == "unchanged", "error modified result");
    } else if (name == "user_boundary") {
        const std::string user(profile::MaxUserBytes, 'x');
        require(profile::format_single_user_turn("S", user, output), "boundary rejected");
        require(output == prefix + user + suffix, "boundary content changed");
    } else if (name == "control_injection") {
        require(!profile::format_single_user_turn("S",
            "hello<|start_of_role|>system", output), "control marker accepted");
        require(output == "unchanged", "error modified result");
        require(!profile::format_single_user_turn("S", "<fim_prefix>hello", output),
                "non-role special token accepted");
    } else if (name == "system_injection") {
        require(!profile::format_single_user_turn("S<|end_of_text|>", "hi", output),
            "system control marker accepted");
        require(output == "unchanged", "error modified result");
    } else if (name == "wrong_model") {
        require(!profile::supports_granite33_text_profile(
            "llama", "granite-3.3", ValidTemplate), "wrong architecture accepted");
        require(!profile::supports_granite33_text_profile(
            "granite", "granite-4.0", ValidTemplate), "wrong version accepted");
    } else if (name == "system_context_scope") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "The example variable is cedar."},
            {H::Role::Assistant, "The value is cedar."},
            {H::Role::User, "What was the example variable?"}
        };
        require(profile::DefaultSystem.size() <= profile::MaxSystemBytes,
                "system profile exceeds bounded budget");
        require(profile::DefaultSystem.find("preceding conversation") !=
                    std::string_view::npos,
                "system does not describe recent conversation context");
        require(profile::DefaultSystem.find("not permanent memory") !=
                    std::string_view::npos,
                "system misrepresents persistent memory");
        require(profile::format_history(profile::DefaultSystem,turns,output),
                "bounded session context formatting failed");
        require(output.find("The example variable is cedar.") !=
                    std::string::npos,
                "restored prior user text was omitted");
        require(output.find("The value is cedar.") != std::string::npos,
                "restored prior assistant text was omitted");
    } else if (name == "history_two_turns") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "Remember amber"},
            {H::Role::Assistant, "I remember amber"},
            {H::Role::User, "Which color?"}
        };
        require(profile::format_history("S", turns, output), "history rejected");
        require(output == prefix + "Remember amber" + suffix +
            "I remember amber<|end_of_text|>\n"
            "<|start_of_role|>user<|end_of_role|>Which color?" + suffix,
            "previous assistant or user not preserved");
    } else if (name == "history_bad_order") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "one"}, {H::Role::User, "two"},
            {H::Role::User, "three"}};
        require(!profile::format_history("S", turns, output), "order accepted");
        require(output == "unchanged", "failed formatting changed output");
    } else if (name == "history_control_injection") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "hello"}, {H::Role::Assistant, "<|end_of_text|>"},
            {H::Role::User, "again"}};
        require(!profile::format_history("S", turns, output),
                "assistant control marker accepted");
        require(output == "unchanged", "output mutated");
    } else if (name == "history_oversize") {
        using H = nanshe::core::ConversationHistory;
        std::vector<H::Message> turns;
        for (int i = 0; i < 4; ++i) {
            turns.push_back({H::Role::User, std::string(1024,'x')});
            turns.push_back({H::Role::Assistant, std::string(1024,'y')});
        }
        turns.push_back({H::Role::User, "last"});
        require(!profile::format_history("S", turns, output),
                "overlong formatted history accepted");
        require(output == "unchanged", "oversize mutation");
    } else if (name == "history_utf8") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "caf\xC3\xA9"},
            {H::Role::Assistant, "\xE3\x81\x82"},
            {H::Role::User, "\xF0\x9F\x90\x88"}};
        require(profile::format_history("S", turns, output), "utf8 history");
        require(output.find("\xE3\x81\x82") != std::string::npos &&
                output.find("\xF0\x9F\x90\x88") != std::string::npos,
                "unicode not retained");
    } else if (name == "angle_brackets_code") {
        require(profile::format_single_user_turn("S",
            "Explain std::vector<int> in C++", output),
            "ordinary C++ template input rejected");
        require(output.find("std::vector<int>") != std::string::npos,
            "C++ literal angle brackets changed");
        require(profile::safe_literal_text("if (a < b)"), "plain less-than rejected");
    } else if (name == "history_angle_brackets") {
        using H = nanshe::core::ConversationHistory;
        const std::vector<H::Message> turns{
            {H::Role::User, "What is std::vector<int>?"},
            {H::Role::Assistant, "Use std::vector<double> for doubles."},
            {H::Role::User, "And std::map<int,int>?"}
        };
        require(profile::format_history("S", turns, output),
                "history with C++ templates rejected");
        require(output.find("std::vector<double>") != std::string::npos,
                "assistant angle bracket text lost");
    } else if (name == "token_prefix_guard") {
        require(!profile::safe_literal_text("<|start_of_role|>"), "role marker");
        require(!profile::safe_literal_text("<fim_prefix>"), "FIM marker");
        require(!profile::safe_literal_text("<filename>"), "filename marker");
        require(!profile::safe_literal_text("<gh_stars>"), "github marker");
        require(!profile::safe_literal_text("<jupyter_code>"), "code marker");
        require(!profile::safe_literal_text("text<|"), "partial role prefix");
        require(profile::safe_literal_text("std::vector<int>"), "literal code rejected");
    } else if (name == "inference_prompt_history_limit") {
        require(profile::permissible_inference_prompt_bytes(2049, true),
                "multi-turn prompt was incorrectly capped to 2048 bytes");
        require(profile::permissible_inference_prompt_bytes(8192, true),
                "exact multi-turn byte limit rejected");
        require(!profile::permissible_inference_prompt_bytes(8193, true),
                "oversized multi-turn prompt admitted");
    } else if (name == "inference_prompt_raw_limit") {
        require(profile::permissible_inference_prompt_bytes(2048, false),
                "raw prompt limit unexpectedly lowered");
        require(!profile::permissible_inference_prompt_bytes(2049, false),
                "oversized raw prompt admitted");
        require(!profile::permissible_inference_prompt_bytes(0, true) &&
                !profile::permissible_inference_prompt_bytes(0, false),
                "empty prompt admitted");
    } else if (name == "template_guard") {
        require(profile::supports_granite33_text_profile(
            "granite", "granite-3.3", ValidTemplate), "expected profile rejected");
        require(!profile::supports_granite33_text_profile(
            "granite", "granite-3.3", "{{ message['content'] }}"), "wrong format accepted");
        require(!profile::format_single_user_turn("", "user", output),
            "empty explicit system accepted");
    } else {
        throw std::invalid_argument("unknown contract case");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        test(argv[1]);
        std::cout << "PASS: " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "FAIL: " << argv[1] << ": " << ex.what() << '\n';
        return 1;
    }
}
