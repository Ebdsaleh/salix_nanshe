#include <engine/llama/Granite33TextChat.h>
#include <iostream>
#include <stdexcept>
#include <string>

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
