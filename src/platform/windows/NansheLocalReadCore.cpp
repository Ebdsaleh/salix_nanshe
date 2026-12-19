// User-authorized bounded read-only Windows text excerpt. No network/tools.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <cstddef>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <sstream>
#include <ostream>
#include <platform/windows/NansheLocalReadCore.h>

namespace {
constexpr std::size_t MaxBytes = 65536; // Single operator-authorized file scan; emitted model evidence remains <=700 bytes.
constexpr std::size_t MaxLines = 80;
constexpr std::size_t MaxColumns = 240;
constexpr std::size_t MaxMatches = 20;
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value) noexcept : h(value) {}
    ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const noexcept { return h != INVALID_HANDLE_VALUE; }
};
bool relative_ok(std::wstring_view input) {
    if (input.empty() || input.size() > 512 ||
        input.front() == L'\\' || input.front() == L'/') return false;
    std::size_t start = 0;
    while (start < input.size()) {
        const auto end = input.find_first_of(L"\\/", start);
        const auto piece = input.substr(start, end == std::wstring_view::npos ?
            input.size() - start : end - start);
        if (piece.empty() || piece == L"." || piece == L".." ||
            piece.back() == L'.' || piece.back() == L' ' ||
            piece.find_first_of(L":*?\"<>|") != std::wstring_view::npos) return false;
        if (end == std::wstring_view::npos) break;
        start = end + 1;
        if (start == input.size()) return false;
    }
    return true;
}
bool final_path(HANDLE h, std::wstring& output) {
    constexpr DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
    const DWORD needed = GetFinalPathNameByHandleW(h, nullptr, 0, flags);
    if (needed == 0 || needed > 32768) return false;
    std::wstring path(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = GetFinalPathNameByHandleW(h, path.data(), needed, flags);
    if (written == 0 || written >= needed) return false;
    path.resize(static_cast<std::size_t>(written));
    output = std::move(path);
    return true;
}
bool contained(const std::wstring& root, const std::wstring& candidate) {
    if (root.empty() || candidate.size() <= root.size()) return false;
    const auto n = static_cast<int>(root.size());
    return CompareStringOrdinal(root.c_str(), n, candidate.c_str(), n, TRUE) ==
        CSTR_EQUAL && candidate[root.size()] == L'\\';
}
bool utf8_path(std::wstring_view input, std::string& result) {
    if (input.empty() || input.size() > 32767) return false;
    const int count = static_cast<int>(input.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        input.data(), count, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return false;
    std::string text(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            input.data(), count, text.data(), bytes, nullptr, nullptr) != bytes)
        return false;
    result = std::move(text);
    return true;
}
bool safe_text(const std::string& data) {
    if (data.size() > MaxBytes) return false;
    for (std::size_t i = 0; i < data.size(); ++i) {
        const auto byte = static_cast<unsigned char>(data[i]);
        if (byte == 0x7f || (byte < 0x20 && byte != '\n' && byte != '\r' &&
            byte != '\t')) return false;
        if (byte == '\r' && (i+1 == data.size() || data[i+1] != '\n'))
            return false;
    }
    if (data.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(),
        static_cast<int>(data.size()), nullptr, 0) > 0;
}

bool literal_query_ok(std::wstring_view text) noexcept {
    if (text.empty() || text.size() > 96) return false;
    for (wchar_t point : text) {
        if (point < 0x20 || point > 0x7e) return false;
    }
    return true;
}
std::size_t utf8_prefix_bytes(std::string_view text,
                              std::size_t column_limit) noexcept {
    // Caller validates full file UTF-8. Never cut a multibyte scalar.
    std::size_t count = 0;
    while (count < text.size() && count < column_limit) {
        const auto byte = static_cast<unsigned char>(text[count]);
        const std::size_t len = byte < 0x80 ? 1 :
            byte < 0xe0 ? 2 : byte < 0xf0 ? 3 : 4;
        if (len > column_limit - count) break;
        count += len;
    }
    return count;
}
void write_excerpt_line(std::size_t number, std::string_view line,
                        std::ostream& out, std::size_t columns) {
    const std::size_t shown = utf8_prefix_bytes(line, columns);
    out << "LINE " << number << ": ";
    out.write(line.data(), static_cast<std::streamsize>(shown));
    if (shown < line.size()) out << " [TRUNCATED]";
    out << '\n';
}

int read_excerpt(const std::wstring& allowed_root, const std::wstring& rel,
                 const std::wstring* literal, std::ostream& out,
                 std::size_t max_matches, std::size_t columns,
                 std::size_t following_lines) {
    if (allowed_root.empty() || allowed_root.size() > 4096 || !relative_ok(rel) ||
        (literal && !literal_query_ok(*literal)))
        return 2;
    Handle root(CreateFileW(allowed_root.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr));
    if (!root.valid()) return 3;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(root.h, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 3;
    std::wstring root_final;
    if (!final_path(root.h, root_final)) return 3;
    while (!root_final.empty() && root_final.back() == L'\\')
        root_final.pop_back();
    std::wstring full(allowed_root);
    if (full.back() != L'\\' && full.back() != L'/') full += L'\\';
    full += rel;
    Handle file(CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file.valid()) return 4;
    if (!GetFileInformationByHandle(file.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return 4;
    std::wstring file_final;
    if (!final_path(file.h, file_final) || !contained(root_final, file_final))
        return 4;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.h, &size) || size.QuadPart < 0 ||
        size.QuadPart > static_cast<LONGLONG>(MaxBytes)) return 5;
    std::string data;
    data.reserve(static_cast<std::size_t>(size.QuadPart));
    char chunk[1024];
    for (;;) {
        DWORD n = 0;
        if (!ReadFile(file.h, chunk, static_cast<DWORD>(sizeof(chunk)), &n, nullptr))
            return 5;
        if (n == 0) break;
        if (static_cast<std::size_t>(n) > MaxBytes - data.size()) return 5;
        data.append(chunk, static_cast<std::size_t>(n));
    }
    if (!safe_text(data)) return 5;
    std::string shown;
    if (!utf8_path(rel, shown)) return 2;
    std::string needle;
    if (literal && !utf8_path(*literal, needle)) return 2;
    SetConsoleOutputCP(CP_UTF8);
    out << "NANSHE READ-ONLY SOURCE: " << shown
              << " (bytes=" << data.size() << ")\n";
    if (literal) out << "FIND literal=" << needle << '\n';
    std::size_t line_no = 0, cursor = 0, matched = 0;
    std::size_t remaining_context_lines = 0;
    bool truncated_matches = false;
    while (cursor < data.size()) {
        const auto end = data.find('\n', cursor);
        const std::size_t count =
            (end == std::string::npos ? data.size() : end) - cursor;
        std::string_view line(data.data() + cursor, count);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        ++line_no;
        if (!literal && line_no > MaxLines) break;
        if (literal && remaining_context_lines != 0) {
            // Include adjacent source implementation lines without making
            // them separate search hits. This is still the same validated
            // file HANDLE and the same bounded, line-cited text.
            write_excerpt_line(line_no, line, out, columns);
            --remaining_context_lines;
        } else if (!literal || line.find(needle) != std::string_view::npos) {
            if (literal && matched >= max_matches) {
                truncated_matches = true;
                break;
            }
            write_excerpt_line(line_no, line, out, columns);
            ++matched;
            if (literal) remaining_context_lines = following_lines;
        }
        if (end == std::string::npos) { cursor = data.size(); break; }
        cursor = end + 1;
    }
    if (literal) {
        out << "MATCHES shown=" << matched << '\n';
        if (truncated_matches)
            out << "[TRUNCATED after " << max_matches << " matching lines]\n";
    } else if (cursor < data.size() && line_no > MaxLines) {
        out << "[TRUNCATED after 80 lines]\n";
    }
    return 0;
}
} // namespace


namespace nanshe::platform::windows {

int print_local_excerpt(const std::wstring& root, const std::wstring& rel,
                        const std::wstring* literal, std::ostream& output) {
    return read_excerpt(root, rel, literal, output, MaxMatches, MaxColumns, 0);
}

LocalEvidence collect_local_evidence(const std::wstring& root,
                                     const std::wstring& rel,
                                     const std::wstring& literal) {
    std::ostringstream captured;
    // A narrower, source-preserving excerpt prevents two long lines from
    // exceeding the 700-byte model grounding budget. The standalone
    // read-file/find-file CLI still displays up to 240 bytes per line.
    // Code symbols benefit from the implementation around the matching
    // signature. Four short, numbered lines (the match + 3 following)
    // retain useful context inside the existing 700-byte evidence cap.
    // Non-code documents keep their existing two matching-line behavior.
    const auto dot = rel.rfind(L'.');
    std::wstring extension = dot == std::wstring::npos ?
        std::wstring{} : rel.substr(dot);
    for (wchar_t& ch : extension) {
        if (ch >= L'A' && ch <= L'Z') ch += (L'a' - L'A');
    }
    const bool code_source = extension == L".cpp" ||
        extension == L".cc" || extension == L".c" ||
        extension == L".hpp" || extension == L".h";
    constexpr std::size_t DocumentColumns = 144;
    constexpr std::size_t CodeColumns = 112;
    const int status = read_excerpt(root, rel, &literal, captured,
                                    code_source ? 1 : 2,
                                    code_source ? CodeColumns : DocumentColumns,
                                    code_source ? 3 : 0);
    if (status != 0) return {status, {}};
    const std::string rendered = captured.str();
    // Two bounded line excerpts + provenance must fit one worker prompt.
    if (rendered.size() > 700) return {5, {}};
    if (rendered.find("LINE ") == std::string::npos) return {6, {}};
    return {0, rendered};
}

} // namespace nanshe::platform::windows
