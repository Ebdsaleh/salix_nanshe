// Fixed-origin, HTTPS GitHub raw content reader. Untrusted source is data.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <winhttp.h>
#include <platform/windows/NansheGithubRead.h>
#include <algorithm>
#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace {
constexpr std::size_t MaxDownload = 65536; // Fixed public GitHub file; emitted evidence remains <=700 bytes.
constexpr std::size_t MaxPrintLines = 20;
constexpr std::size_t MaxLineBytes = 200;

struct Internet {
    HINTERNET handle;
    explicit Internet(HINTERNET raw) noexcept : handle(raw) {}
    ~Internet() { if (handle) WinHttpCloseHandle(handle); }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
    bool valid() const noexcept { return handle != nullptr; }
};

bool safe_name(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > 80 ||
        value.front() == L'.' || value.back() == L'.') return false;
    for (wchar_t c : value) {
        if (!((c >= L'a' && c <= L'z') ||
              (c >= L'A' && c <= L'Z') ||
              (c >= L'0' && c <= L'9') ||
              c == L'.' || c == L'-' || c == L'_')) return false;
    }
    return true;
}
bool safe_commit(std::wstring_view value) noexcept {
    if (value.size() != 40) return false;
    for (wchar_t c : value) {
        if (!((c >= L'a' && c <= L'f') ||
              (c >= L'A' && c <= L'F') ||
              (c >= L'0' && c <= L'9'))) return false;
    }
    return true;
}
bool safe_path(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > 240 || value.front() == L'/')
        return false;
    std::size_t pos = 0;
    while (pos < value.size()) {
        const auto next = value.find(L'/', pos);
        const auto part = value.substr(pos, next == std::wstring_view::npos
            ? value.size() - pos : next - pos);
        if (part.empty() || part == L"." || part == L".." ||
            part.back() == L'.' || part.back() == L' ' ||
            part.find(L"\\") != std::wstring_view::npos) return false;
        for (wchar_t c : part) {
            if (!((c >= L'a' && c <= L'z') ||
                  (c >= L'A' && c <= L'Z') ||
                  (c >= L'0' && c <= L'9') ||
                  c == L'.' || c == L'-' || c == L'_')) return false;
        }
        if (next == std::wstring_view::npos) break;
        pos = next + 1;
    }
    return true;
}
bool safe_literal(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > 96) return false;
    for (wchar_t c : value) {
        if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
}
std::string ascii(std::wstring_view wide) {
    std::string text;
    text.reserve(wide.size());
    for (wchar_t c : wide) text.push_back(static_cast<char>(c));
    return text;
}
bool safe_utf8_text(const std::string& data) {
    if (data.empty() || data.size() > MaxDownload) return false;
    for (std::size_t i = 0; i < data.size(); ++i) {
        const auto c = static_cast<unsigned char>(data[i]);
        if (c == 0x7f || (c < 0x20 && c != '\r' && c != '\n' && c != '\t'))
            return false;
        if (c == '\r' && (i + 1 == data.size() || data[i + 1] != '\n'))
            return false;
    }
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        data.data(), static_cast<int>(data.size()), nullptr, 0) > 0;
}
std::size_t safe_prefix(std::string_view line) noexcept {
    std::size_t used = 0;
    while (used < line.size() && used < MaxLineBytes) {
        const auto byte = static_cast<unsigned char>(line[used]);
        const std::size_t n = byte < 0x80 ? 1 : byte < 0xe0 ? 2 :
            byte < 0xf0 ? 3 : 4;
        if (n > MaxLineBytes - used) break;
        used += n;
    }
    return used;
}
int write_lines(const std::string& text,
                const std::string& source,
                const std::string& url,
                const std::string& literal,
                std::ostream& output, std::size_t max_matches) {
    if (!safe_utf8_text(text) || max_matches == 0 ||
        max_matches > MaxPrintLines) return 5;
    std::ostringstream rendered;
    rendered << "NANSHE GITHUB SOURCE: " << source << '\n'
             << "SOURCE URL: " << url << '\n'
             << "FIND literal=" << literal << '\n';
    std::size_t cursor=0, line_number=0, matched=0;
    bool overflow=false;
    while (cursor < text.size()) {
        const auto newline=text.find('\n',cursor);
        const auto len=(newline==std::string::npos?text.size():newline)-cursor;
        std::string_view line(text.data()+cursor,len);
        if (!line.empty()&&line.back()=='\r')line.remove_suffix(1);
        ++line_number;
        if (line.find(literal) != std::string_view::npos) {
            if (matched == max_matches) {overflow=true;break;}
            const auto n=safe_prefix(line);
            rendered<<"LINE "<<line_number<<": ";
            rendered.write(line.data(),static_cast<std::streamsize>(n));
            if (n<line.size())rendered<<" [TRUNCATED]";
            rendered<<'\n';
            ++matched;
        }
        if (newline==std::string::npos)break;
        cursor=newline+1;
    }
    rendered<<"MATCHES shown="<<matched<<'\n';
    if (overflow)rendered<<"[TRUNCATED matching lines]\n";
    output << rendered.str();
    return 0;
}
int github_read(const std::wstring& owner, const std::wstring& repo,
                const std::wstring& sha, const std::wstring& path,
                const std::wstring& query, std::ostream& output,
                std::size_t max_matches) {
    if (!safe_name(owner) || !safe_name(repo) ||
        !safe_commit(sha) || !safe_path(path) || !safe_literal(query))
        return 2;
    // Only one fixed host, exact SHA and conservative ASCII path segments.
    // Do not follow redirects; public repositories only, no credentials.
    const std::wstring request_path = L"/" + owner + L"/" + repo + L"/" +
                                       sha + L"/" + path;
    Internet session(WinHttpOpen(L"SalixNanshe/0.1 (read-only)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.valid()) return 3;
    if (!WinHttpSetTimeouts(session.handle, 3000, 3000, 5000, 5000))
        return 3;
    Internet connection(WinHttpConnect(session.handle,
        L"raw.githubusercontent.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.valid()) return 3;
    Internet request(WinHttpOpenRequest(connection.handle,
        L"GET", request_path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.valid()) return 3;
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY,
        &redirects, sizeof(redirects))) return 3;
    if (!WinHttpSendRequest(request.handle,
            WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA,
            0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) return 3;
    DWORD status=0, size=static_cast<DWORD>(sizeof(status));
    if (!WinHttpQueryHeaders(request.handle,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
            WINHTTP_NO_HEADER_INDEX)) return 3;
    if (status != 200) return 4;
    std::string body;
    for (;;) {
        char buffer[1024];
        DWORD count = 0;
        if (!WinHttpReadData(request.handle, buffer, static_cast<DWORD>(sizeof(buffer)), &count))
            return 3;
        if (count == 0) break;
        if (static_cast<std::size_t>(count) > MaxDownload - body.size())
            return 5;
        body.append(buffer,static_cast<std::size_t>(count));
    }
    const std::string label=ascii(owner)+"/"+ascii(repo)+"@"+ascii(sha)+
                            ":"+ascii(path);
    const std::string url="https://github.com/"+ascii(owner)+"/"+
                          ascii(repo)+"/blob/"+ascii(sha)+"/"+ascii(path);
    return write_lines(body,label,url,ascii(query),output,max_matches);
}
} // namespace

namespace nanshe::platform::windows {
int print_github_file(const std::wstring& owner, const std::wstring& repo,
                      const std::wstring& commit, const std::wstring& path,
                      const std::wstring& literal, std::ostream& output) {
    return github_read(owner,repo,commit,path,literal,output,MaxPrintLines);
}
GithubEvidence collect_github_evidence(const std::wstring& owner,
                      const std::wstring& repo, const std::wstring& commit,
                      const std::wstring& path, const std::wstring& literal) {
    std::ostringstream output;
    const int status=github_read(owner,repo,commit,path,literal,output,2);
    if (status != 0) return {status,{}};
    const std::string text=output.str();
    if (text.size() > 700) return {5,{}};
    if (text.find("LINE ")==std::string::npos) return {6,{}};
    return {0,text};
}
bool github_read_contract_self_test() {
    if (!safe_name(L"salix_nanshe") || safe_name(L".hidden") ||
        !safe_commit(L"0123456789abcdef0123456789abcdef01234567") ||
        safe_commit(L"test") || !safe_path(L"docs/README.md") ||
        safe_path(L"../secret.txt") || safe_path(L"README.md:ads") ||
        safe_path(L"x//secret.txt") || !safe_literal(L"Granite") ||
        safe_literal(L"bad\nquery"))return false;
    std::ostringstream out;
    if (write_lines("line one\nGranite 3.3\nlast line\n",
            "owner/repo@sha:README.md","https://github.com/example",
            "Granite",out,2)!=0 ||
        out.str().find("LINE 2: Granite 3.3")==std::string::npos)
        return false;
    std::ostringstream miss;
    if (write_lines("a\nb\n","owner/repo@sha:README.md",
            "https://github.com/example","needle",miss,2)!=0 ||
        miss.str().find("MATCHES shown=0")==std::string::npos)
        return false;
    return true;
}
} // namespace nanshe::platform::windows
