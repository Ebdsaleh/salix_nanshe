#include <bicp/CxxLex.h>
#include <cctype>

namespace nanshe::bicp {

std::string cxx_blank_literals(std::string_view in) {
    std::string out(in);
    enum class St { Code, Line, Block, Str, Chr, Raw } st = St::Code;
    std::string raw_end;
    auto hexd = [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; };
    for (std::size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        const char n = i + 1 < in.size() ? in[i + 1] : '\0';
        switch (st) {
        case St::Code:
            if (c == '/' && n == '/') { st = St::Line; out[i] = ' '; out[i + 1] = ' '; ++i; }
            else if (c == '/' && n == '*') { st = St::Block; out[i] = ' '; out[i + 1] = ' '; ++i; }
            else if (c == 'R' && n == '"' && (i == 0 || !(std::isalnum(static_cast<unsigned char>(in[i - 1])) || in[i - 1] == '_'))) {
                const std::size_t open = in.find('(', i + 2);
                if (open != std::string_view::npos && open - (i + 2) <= 16) {
                    raw_end = ")" + std::string(in.substr(i + 2, open - (i + 2))) + "\"";
                    st = St::Raw;
                    i = open;
                }
            }
            else if (c == '"') st = St::Str;
            else if (c == '\'' && !(i > 0 && hexd(in[i - 1]) && hexd(n))) st = St::Chr;
            break;
        case St::Line:
            if (c == '\n') st = St::Code; else out[i] = ' ';
            break;
        case St::Block:
            if (c == '*' && n == '/') { out[i] = ' '; out[i + 1] = ' '; ++i; st = St::Code; }
            else if (c != '\n') out[i] = ' ';
            break;
        case St::Str:
        case St::Chr: {
            const char close = st == St::Str ? '"' : '\'';
            if (c == '\\' && n != '\0' && n != '\n') { out[i] = ' '; out[i + 1] = ' '; ++i; }
            else if (c == close) st = St::Code;
            else if (c == '\n') st = St::Code;            // unterminated: recover at end of line
            else out[i] = ' ';
            break;
        }
        case St::Raw:
            if (in.compare(i, raw_end.size(), raw_end) == 0) { i += raw_end.size() - 1; st = St::Code; }
            else if (c != '\n') out[i] = ' ';
            break;
        }
    }
    return out;
}

void cxx_line_depths(std::string_view bytes, const std::vector<std::uint64_t>& line_starts,
                     std::vector<std::uint32_t>& depth_start, std::vector<std::uint32_t>& depth_end) {
    const std::string code = cxx_blank_literals(bytes);
    depth_start.assign(line_starts.size(), 0);
    depth_end.assign(line_starts.size(), 0);
    std::vector<bool> stack;          // true = namespace-like block
    std::uint32_t depth = 0;
    bool pending_ns = false;
    std::size_t line = 0;
    if (!line_starts.empty()) depth_start[0] = 0;
    auto word_at = [&](std::size_t i, const char* w) {
        const std::size_t len = std::char_traits<char>::length(w);
        if (code.compare(i, len, w) != 0) return false;
        const bool before = i == 0 || !(std::isalnum(static_cast<unsigned char>(code[i - 1])) || code[i - 1] == '_');
        const bool after = i + len >= code.size() || !(std::isalnum(static_cast<unsigned char>(code[i + len])) || code[i + len] == '_');
        return before && after;
    };
    for (std::size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        if (word_at(i, "namespace") || word_at(i, "extern")) pending_ns = true;
        else if (c == ';') pending_ns = false;
        else if (c == '{') {
            stack.push_back(pending_ns);
            if (!pending_ns) ++depth;
            pending_ns = false;
        } else if (c == '}') {
            if (!stack.empty()) {
                if (!stack.back() && depth > 0) --depth;
                stack.pop_back();
            }
        } else if (c == '(') {
            pending_ns = false;   // `extern int f(...)` opens no block; only `extern "C" {` does
        }
        if (c == '\n') {
            if (line < depth_end.size()) depth_end[line] = depth;
            ++line;
            if (line < depth_start.size()) depth_start[line] = depth;
        }
    }
    for (std::size_t l = line; l < depth_end.size(); ++l) depth_end[l] = depth;
}

} // namespace nanshe::bicp
