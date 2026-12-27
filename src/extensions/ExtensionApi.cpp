#include "ExtensionApi.h"
#ifdef _WIN32
#include <datapacket/windows/research/ExtensionHost.h>
#include <windows.h>
#include <wchar.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace nanshe::extensions {
namespace {

namespace fs = std::filesystem;

struct Handler {
    ExtensionRecord descriptor;
    AvailabilityFn available;
    InvokeFn invoke;
};

std::vector<Handler>& handlers() {
    static std::vector<Handler> items;
    return items;
}

bool read_text(const fs::path& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool write_text(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

std::map<std::string, bool> default_enabled() {
    return {{kPdfWorkspace, true},
            {kLocalNotes, true},
            {kOnlineResearch, false},
            {kLocalFiles, true},
            {kProjectContext, true},
            {kGitWorkspace, true},
            {kBuildEvidence, true},
            {kEvidenceIntegrity, true}};
}

bool load_enabled(const std::string& state_dir, std::map<std::string, bool>& enabled) {
    enabled = default_enabled();
    std::string text;
    if (!read_text(fs::path(state_dir) / "extensions.txt", text)) return true;
    std::istringstream in(text);
    std::string magic;
    if (!(in >> magic) || magic != "NSEXT1") return false;
    std::string id;
    int flag = 1;
    while (in >> id >> flag) enabled[id] = flag != 0;
    return true;
}

bool persist_enabled(const std::string& state_dir, const std::map<std::string, bool>& enabled) {
    std::ostringstream out;
    out << "NSEXT1\n";
    const char* order[] = {kPdfWorkspace, kLocalNotes, kOnlineResearch, kLocalFiles, kProjectContext,
                           kGitWorkspace, kBuildEvidence, kEvidenceIntegrity};
    std::map<std::string, bool> written;
    for (const char* id : order) {
        const auto it = enabled.find(id);
        const bool flag = it == enabled.end() ? default_enabled()[id] : it->second;
        out << id << " " << (flag ? 1 : 0) << "\n";
        written[id] = true;
    }
    for (const auto& item : enabled) {
        if (!written[item.first]) out << item.first << " " << (item.second ? 1 : 0) << "\n";
    }
    return write_text(fs::path(state_dir) / "extensions.txt", out.str());
}

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}
#endif

bool pdf_available() {
#ifdef _WIN32
    const auto listed = nanshe::win_research::list_extensions(L"");
    for (const auto& info : listed) {
        if (info.id == kPdfWorkspace) return info.available;
    }
#endif
    return false;
}

ExtensionResponse notes_invoke(const ExtensionRequest& request) {
    ExtensionResponse response;
    response.id = request.id;
    const auto workspace = request.args.find("workspace");
    if (workspace == request.args.end() || workspace->second.empty()) {
        response.status = "error";
        response.detail = "local_notes requires workspace";
        return response;
    }
    const fs::path notes_path = fs::path(workspace->second) / "notes.txt";
    std::vector<std::pair<unsigned, std::string>> notes;
    std::string text;
    if (read_text(notes_path, text)) {
        std::istringstream in(text);
        std::string magic;
        if (!(in >> magic) || magic != "NSNOTE1") {
            response.status = "error";
            response.detail = "local_notes workspace unreadable";
            return response;
        }
        std::string key;
        while (in >> key) {
            if (key != "NOTE") {
                std::string skip;
                std::getline(in, skip);
                continue;
            }
            unsigned index = 0;
            in >> index;
            std::string line;
            std::getline(in >> std::ws, line);
            notes.push_back({index, line});
        }
    }
    std::ostringstream payload;
    if (request.op == "add") {
        const auto value = request.args.find("text");
        if (value == request.args.end() || value->second.empty()) {
            response.status = "error";
            response.detail = "local_notes add requires text";
            return response;
        }
        notes.push_back({static_cast<unsigned>(notes.size()), value->second});
        std::ostringstream stored;
        stored << "NSNOTE1\n";
        for (const auto& note : notes) stored << "NOTE " << note.first << " " << note.second << "\n";
        if (!write_text(notes_path, stored.str())) {
            response.status = "error";
            response.detail = "local_notes persist failed";
            return response;
        }
        payload << "NOTE added index=" << notes.back().first << " text=" << notes.back().second << "\n";
        response.ok = true;
        response.status = "ok";
        response.detail = "completed";
        response.payload = payload.str();
        response.exit_code = 0;
        return response;
    }
    if (request.op == "list") {
        payload << "NOTES count=" << notes.size() << "\n";
        for (const auto& note : notes) payload << "NOTE " << note.first << " " << note.second << "\n";
        response.ok = true;
        response.status = "ok";
        response.detail = "completed";
        response.payload = payload.str();
        response.exit_code = 0;
        return response;
    }
    if (request.op == "search") {
        const auto query = request.args.find("query");
        if (query == request.args.end() || query->second.empty()) {
            response.status = "error";
            response.detail = "local_notes search requires query";
            return response;
        }
        int matches = 0;
        for (const auto& note : notes) {
            if (note.second.find(query->second) != std::string::npos) {
                payload << "MATCH note=" << note.first << " text=" << note.second << "\n";
                ++matches;
            }
        }
        payload << "SEARCH matches=" << matches << " query=" << query->second << "\n";
        response.ok = matches > 0;
        response.status = matches > 0 ? "ok" : "held";
        response.detail = matches > 0 ? "completed" : "no matching notes";
        response.payload = payload.str();
        response.exit_code = matches > 0 ? 0 : 2;
        return response;
    }
    response.status = "error";
    response.detail = "local_notes unknown operation";
    return response;
}

ExtensionResponse pdf_invoke(const ExtensionRequest& request) {
    ExtensionResponse response;
    response.id = request.id;
#ifdef _WIN32
    std::vector<std::wstring> owned;
    if (!request.op.empty()) owned.push_back(utf8_to_wide(request.op));
    for (int i = 0;; ++i) {
        const auto it = request.args.find("argv" + std::to_string(i));
        if (it == request.args.end()) break;
        owned.push_back(utf8_to_wide(it->second));
    }
    if (owned.empty()) {
        response.status = "error";
        response.detail = "pdf_workspace requires an operator command";
        return response;
    }
    std::vector<wchar_t*> argv;
    for (auto& arg : owned) argv.push_back(arg.data());
    const auto host = nanshe::win_research::invoke_extension(
        utf8_to_wide(request.state_dir), request.id, static_cast<int>(argv.size()), argv.data());
    response.ok = host.ok;
    response.status = host.status;
    response.detail = host.detail;
    response.exit_code = host.exit_code;
    return response;
#else
    response.status = "held";
    response.detail = "pdf_workspace is a Windows development extension";
    response.exit_code = 2;
    return response;
#endif
}

constexpr std::size_t kFilesMaxVisit = 256;
constexpr int kFilesMaxDepth = 8;
constexpr std::uintmax_t kFilesMaxBytes = 65536;
constexpr std::size_t kFilesMaxRead = 8192;
constexpr std::size_t kFilesMaxMatches = 32;
constexpr std::size_t kFilesMaxQuery = 128;
constexpr std::size_t kFilesMaxList = 128;

std::string fold_path_text(std::string text) {
#ifdef _WIN32
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c == '/') c = '\\';
    }
#endif
    return text;
}

bool is_reparse_path(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    if (!ec && fs::is_symlink(status)) return true;
#ifdef _WIN32
    const DWORD attr = GetFileAttributesW(path.wstring().c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return fs::exists(path, ec);
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return true;
#endif
    return false;
}

bool credential_name(const fs::path& path) {
    std::string name = path.filename().string();
    for (char& c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    if (name == ".env" || name.compare(0, 5, ".env.") == 0) return true;
    return name == "id_rsa" || name == "id_ed25519" || name == "id_ecdsa" || name == "credentials" ||
           name == "credentials.json" || name == ".git-credentials" || name == ".netrc" || name == ".npmrc";
}

std::string relative_display(const fs::path& root, const fs::path& path) {
    std::error_code ec;
    auto rel = fs::relative(path, root, ec);
    if (ec || rel.empty()) return path.filename().generic_string();
    return rel.generic_string();
}

std::int64_t mtime_seconds(const fs::path& path) {
    std::error_code ec;
    const auto stamp = fs::last_write_time(path, ec);
    if (ec) return 0;
    const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        stamp - decltype(stamp)::clock::now() + std::chrono::system_clock::now());
    return std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
}

bool confine_path(const fs::path& root, const fs::path& requested, fs::path& canonical, std::string& error) {
    std::error_code ec;
    if (root.empty() || !fs::exists(root, ec) || !fs::is_directory(fs::symlink_status(root, ec))) {
        error = "authorised root unreadable";
        return false;
    }
    if (is_reparse_path(root)) {
        error = "authorised root is a reparse point";
        return false;
    }
    const auto root_can = fs::weakly_canonical(root, ec);
    if (ec) {
        error = "authorised root unreadable";
        return false;
    }
    const fs::path candidate = requested.is_absolute() ? requested : (root_can / requested);
    const auto cand_can = fs::weakly_canonical(candidate, ec);
    if (ec) {
        error = "path unreadable";
        return false;
    }
    const std::string root_text = fold_path_text(root_can.string());
    const std::string cand_text = fold_path_text(cand_can.string());
    const bool same = cand_text == root_text;
    const bool nested = cand_text.size() > root_text.size() &&
                        cand_text.compare(0, root_text.size(), root_text) == 0 &&
                        (cand_text[root_text.size()] == '\\' || cand_text[root_text.size()] == '/');
    if (!same && !nested) {
        error = "path outside authorised workspace";
        return false;
    }
    fs::path cursor = cand_can;
    while (true) {
        if (is_reparse_path(cursor) && fold_path_text(cursor.string()) != root_text) {
            error = "reparse point refused";
            return false;
        }
        if (fold_path_text(cursor.string()) == root_text) break;
        const auto parent = cursor.parent_path();
        if (parent == cursor) break;
        cursor = parent;
    }
    canonical = cand_can;
    return true;
}

bool parse_line_bound(const std::map<std::string, std::string>& args, const char* key, unsigned& value,
                      bool& present) {
    present = false;
    const auto it = args.find(key);
    if (it == args.end() || it->second.empty()) return true;
    present = true;
    try {
        const unsigned long parsed = std::stoul(it->second);
        if (parsed == 0 || parsed > 100000) return false;
        value = static_cast<unsigned>(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

bool looks_binary(const std::string& text) {
    return text.find('\0') != std::string::npos;
}

ExtensionResponse files_error(const std::string& id, const std::string& detail) {
    ExtensionResponse response;
    response.id = id;
    response.status = "error";
    response.detail = detail;
    response.exit_code = 1;
    return response;
}

ExtensionResponse files_ok(const std::string& id, const std::string& payload) {
    ExtensionResponse response;
    response.id = id;
    response.ok = true;
    response.status = "ok";
    response.detail = "completed";
    response.payload = payload;
    response.exit_code = 0;
    return response;
}

std::string folded_name(const fs::path& path) {
    std::string name = path.filename().string();
    for (char& c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return name;
}

bool excluded_dir_name(const fs::path& path) {
    const std::string name = folded_name(path);
    return name == ".git" || name == ".svn" || name == "build" || name == "cmake-build" ||
           name == "node_modules" || name == "__pycache__" || name == ".vs" || name == "out" ||
           name == "dist" || name == "vendor";
}

bool excluded_file_name(const fs::path& path) {
    const std::string name = folded_name(path);
    const auto dot = name.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    return ext == ".exe" || ext == ".dll" || ext == ".obj" || ext == ".o" || ext == ".lib" ||
           ext == ".png" || ext == ".jpg" || ext == ".pdf" || ext == ".zip" || ext == ".pyc";
}

bool collect_entries(const fs::path& root, const fs::path& start, std::vector<fs::path>& out, std::string& error,
                     bool* truncated = nullptr, std::size_t max_visit = kFilesMaxVisit,
                     std::size_t max_list = kFilesMaxList) {
    std::vector<std::pair<fs::path, int>> stack{{start, 0}};
    std::size_t visits = 0;
    while (!stack.empty()) {
        const auto current = stack.back();
        stack.pop_back();
        if (++visits > max_visit) {
            if (truncated) {
                *truncated = true;
                break;
            }
            error = "traversal limit reached";
            return false;
        }
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(current.first, ec))) continue;
        for (fs::directory_iterator it(current.first, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) {
                error = "directory unreadable";
                return false;
            }
            const auto child = it->path();
            if (is_reparse_path(child)) continue;
            if (excluded_dir_name(child) || credential_name(child)) continue;
            fs::path confined;
            std::string confine_error;
            if (!confine_path(root, child, confined, confine_error)) continue;
            out.push_back(confined);
            if (out.size() > max_list) {
                if (truncated) {
                    *truncated = true;
                    out.resize(max_list);
                    std::sort(out.begin(), out.end());
                    return true;
                }
                error = "list limit reached";
                return false;
            }
            if (fs::is_directory(fs::symlink_status(child, ec)) && current.second + 1 < kFilesMaxDepth) {
                stack.push_back({child, current.second + 1});
            }
        }
    }
    std::sort(out.begin(), out.end());
    return true;
}

ExtensionResponse local_files_invoke(const ExtensionRequest& request) {
    const auto root_it = request.args.find("root") != request.args.end() ? request.args.find("root")
                                                                        : request.args.find("workspace");
    if (root_it == request.args.end() || root_it->second.empty()) {
        return files_error(request.id, "local_files requires root");
    }
    const fs::path root = root_it->second;
    const auto path_it = request.args.find("path");
    const fs::path requested = (path_it == request.args.end() || path_it->second.empty())
                                   ? fs::path(".")
                                   : fs::path(path_it->second);
    fs::path canonical;
    std::string error;
    if (!confine_path(root, requested, canonical, error)) return files_error(request.id, error);
    if (credential_name(canonical) && request.op != "list") {
        return files_error(request.id, "credential path refused");
    }

    std::error_code ec;
    if (request.op == "list") {
        if (!fs::exists(canonical, ec)) return files_error(request.id, "path not found");
        std::vector<fs::path> entries;
        if (fs::is_directory(fs::symlink_status(canonical, ec))) {
            if (!collect_entries(root, canonical, entries, error)) return files_error(request.id, error);
        } else {
            entries.push_back(canonical);
        }
        std::ostringstream payload;
        payload << "LIST count=" << entries.size()
                << " path=" << relative_display(fs::weakly_canonical(root), canonical) << "\n";
        const auto root_can = fs::weakly_canonical(root);
        for (const auto& entry : entries) {
            const auto status = fs::symlink_status(entry, ec);
            const char* type = fs::is_directory(status) ? "dir" : (fs::is_regular_file(status) ? "file" : "other");
            const auto size = fs::is_regular_file(status) ? fs::file_size(entry, ec) : 0;
            payload << "ENTRY type=" << type << " path=" << relative_display(root_can, entry) << " size=" << size
                    << " mtime=" << mtime_seconds(entry) << "\n";
        }
        return files_ok(request.id, payload.str());
    }

    if (request.op == "inspect") {
        if (!fs::exists(canonical, ec)) return files_error(request.id, "path not found");
        const auto status = fs::symlink_status(canonical, ec);
        const char* type = fs::is_directory(status) ? "dir" : (fs::is_regular_file(status) ? "file" : "other");
        const auto size = fs::is_regular_file(status) ? fs::file_size(canonical, ec) : 0;
        std::ostringstream payload;
        payload << "META path=" << relative_display(fs::weakly_canonical(root), canonical) << " type=" << type
                << " size=" << size << " mtime=" << mtime_seconds(canonical) << "\n";
        return files_ok(request.id, payload.str());
    }

    if (request.op == "read") {
        if (!fs::is_regular_file(fs::symlink_status(canonical, ec))) {
            return files_error(request.id, "path is not a readable file");
        }
        const auto size = fs::file_size(canonical, ec);
        if (ec || size > kFilesMaxBytes) return files_error(request.id, "file exceeds size limit");
        std::string text;
        if (!read_text(canonical, text)) return files_error(request.id, "file unreadable");
        if (looks_binary(text)) return files_error(request.id, "binary file refused");
        unsigned start = 1;
        unsigned end = 0;
        bool has_start = false;
        bool has_end = false;
        if (!parse_line_bound(request.args, "start", start, has_start) ||
            !parse_line_bound(request.args, "end", end, has_end)) {
            return files_error(request.id, "invalid line range");
        }
        if (has_end && end < start) return files_error(request.id, "invalid line range");
        (void)has_start;
        std::istringstream in(text);
        std::string line;
        unsigned number = 0;
        std::ostringstream payload;
        std::size_t emitted = 0;
        unsigned last = 0;
        while (std::getline(in, line)) {
            ++number;
            if (number < start) continue;
            if (has_end && number > end) break;
            if (emitted + line.size() + 16 > kFilesMaxRead) {
                return files_error(request.id, "read exceeds size limit");
            }
            payload << "LINE " << number << " " << line << "\n";
            emitted += line.size() + 16;
            last = number;
        }
        if (last == 0 && number < start) return files_error(request.id, "line range outside file");
        std::ostringstream header;
        header << "READ path=" << relative_display(fs::weakly_canonical(root), canonical) << " start=" << start
               << " end=" << (last == 0 ? start : last) << "\n"
               << payload.str();
        return files_ok(request.id, header.str());
    }

    if (request.op == "search") {
        const auto query_it = request.args.find("query");
        if (query_it == request.args.end() || query_it->second.empty() || query_it->second.size() > kFilesMaxQuery) {
            return files_error(request.id, "local_files search requires query");
        }
        if (!fs::exists(canonical, ec)) return files_error(request.id, "path not found");
        std::vector<fs::path> entries;
        if (fs::is_directory(fs::symlink_status(canonical, ec))) {
            if (!collect_entries(root, canonical, entries, error)) return files_error(request.id, error);
        } else {
            entries.push_back(canonical);
        }
        const auto root_can = fs::weakly_canonical(root);
        std::ostringstream payload;
        std::size_t matches = 0;
        for (const auto& entry : entries) {
            if (matches >= kFilesMaxMatches) break;
            const auto rel = relative_display(root_can, entry);
            if (rel.find(query_it->second) != std::string::npos) {
                payload << "MATCH kind=name path=" << rel << "\n";
                ++matches;
            }
            if (!fs::is_regular_file(fs::symlink_status(entry, ec)) || credential_name(entry)) continue;
            const auto size = fs::file_size(entry, ec);
            if (ec || size > kFilesMaxBytes) continue;
            std::string text;
            if (!read_text(entry, text) || looks_binary(text)) continue;
            std::istringstream in(text);
            std::string line;
            unsigned number = 0;
            while (std::getline(in, line) && matches < kFilesMaxMatches) {
                ++number;
                if (line.find(query_it->second) != std::string::npos) {
                    payload << "MATCH kind=content path=" << rel << " line=" << number << " text=" << line << "\n";
                    ++matches;
                }
            }
        }
        payload << "SEARCH matches=" << matches << " query=" << query_it->second << "\n";
        if (matches == 0) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no matching files";
            held.payload = payload.str();
            held.exit_code = 2;
            return held;
        }
        return files_ok(request.id, payload.str());
    }

    return files_error(request.id, "local_files unknown operation");
}

constexpr std::size_t kContextMaxVisit = 1024;
constexpr std::size_t kContextMaxList = 512;
constexpr std::size_t kContextMaxExcerpts = 8;
constexpr std::size_t kContextMaxRelated = 6;
constexpr std::size_t kContextExcerptRadius = 2;
constexpr std::size_t kContextMaxPayload = 6144;

bool source_like(const fs::path& path) {
    const std::string name = folded_name(path);
    const auto dot = name.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    return ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".c" || ext == ".cc" || ext == ".py" ||
           ext == ".md" || ext == ".txt" || ext == ".cmake" || name == "cmakelists.txt" || name == "readme.md";
}

std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) lines.push_back(line);
    return lines;
}

bool append_bounded(std::ostringstream& payload, const std::string& line, bool& truncated) {
    if (payload.tellp() >= 0 && static_cast<std::size_t>(payload.tellp()) + line.size() + 1 > kContextMaxPayload) {
        truncated = true;
        return false;
    }
    payload << line;
    return true;
}

ExtensionResponse project_context_invoke(const ExtensionRequest& request) {
    const auto root_it = request.args.find("root") != request.args.end() ? request.args.find("root")
                                                                        : request.args.find("workspace");
    if (root_it == request.args.end() || root_it->second.empty()) {
        return files_error(request.id, "project_context requires root");
    }
    const fs::path root = root_it->second;
    const auto path_it = request.args.find("path");
    const fs::path requested = (path_it == request.args.end() || path_it->second.empty())
                                   ? fs::path(".")
                                   : fs::path(path_it->second);
    fs::path canonical;
    std::string error;
    if (!confine_path(root, requested, canonical, error)) return files_error(request.id, error);

    std::error_code ec;
    const auto root_can = fs::weakly_canonical(root);
    bool truncated = false;
    std::vector<fs::path> entries;
    if (fs::is_directory(fs::symlink_status(canonical, ec))) {
        if (!collect_entries(root, canonical, entries, error, &truncated, kContextMaxVisit, kContextMaxList)) {
            return files_error(request.id, error);
        }
    } else {
        entries.push_back(canonical);
    }

    if (request.op == "overview") {
        std::ostringstream payload;
        append_bounded(payload, "OVERVIEW root=.\n", truncated);
        append_bounded(payload, "ANALYSIS mode=text-match semantic=unsupported\n", truncated);
        const char* manifests[] = {"CMakeLists.txt", "README.md", "package.json", "Cargo.toml",
                                   "go.mod",         "pyproject.toml", "Makefile"};
        for (const char* name : manifests) {
            const auto candidate = root_can / name;
            if (fs::is_regular_file(fs::symlink_status(candidate, ec)) && !credential_name(candidate)) {
                append_bounded(payload, std::string("MANIFEST path=") + name + "\n", truncated);
            }
        }
        const char* dirs[] = {"src", "include", "docs", "tests", "integration"};
        for (const char* name : dirs) {
            const auto candidate = root_can / name;
            if (fs::is_directory(fs::symlink_status(candidate, ec)) && !is_reparse_path(candidate)) {
                append_bounded(payload, std::string("DIR path=") + name + "\n", truncated);
            }
        }
        std::size_t sources = 0;
        std::size_t docs = 0;
        for (const auto& entry : entries) {
            if (!fs::is_regular_file(fs::symlink_status(entry, ec)) || excluded_file_name(entry)) continue;
            const auto rel = relative_display(root_can, entry);
            const std::string name = folded_name(entry);
            if (name.size() >= 3 && name.substr(name.size() - 3) == ".md") {
                if (docs < 8) append_bounded(payload, "DOC path=" + rel + "\n", truncated);
                ++docs;
            } else if (source_like(entry)) {
                if (sources < 12) append_bounded(payload, "SOURCE path=" + rel + "\n", truncated);
                ++sources;
            }
        }
        if (sources > 12 || docs > 8) truncated = true;
        append_bounded(payload, std::string("COUNTS sources=") + std::to_string(sources) +
                                    " docs=" + std::to_string(docs) + " entries=" + std::to_string(entries.size()) +
                                    "\n",
                       truncated);
        append_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        return files_ok(request.id, payload.str());
    }

    if (request.op == "lookup" || request.op == "context") {
        auto query_it = request.args.find("query");
        if (query_it == request.args.end() || query_it->second.empty()) query_it = request.args.find("symbol");
        if (query_it == request.args.end() || query_it->second.empty() || query_it->second.size() > kFilesMaxQuery) {
            return files_error(request.id, "project_context lookup requires query");
        }
        std::ostringstream payload;
        append_bounded(payload, "LOOKUP query=" + query_it->second + "\n", truncated);
        append_bounded(payload, "ANALYSIS mode=text-match semantic=unsupported\n", truncated);
        std::size_t excerpts = 0;
        std::set<std::string> related;
        std::set<std::string> matched_dirs;
        std::vector<fs::path> ordered = entries;
        std::stable_sort(ordered.begin(), ordered.end(), [&](const fs::path& left, const fs::path& right) {
            const auto rank = [&](const fs::path& path) {
                const std::string name = folded_name(path);
                std::string query = query_it->second;
                for (char& c : query) {
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
                }
                int score = 3;
                if (name.find(query) != std::string::npos) score = 0;
                else if (name.size() >= 4 && (name.substr(name.size() - 4) == ".cpp" ||
                                              name.substr(name.size() - 2) == ".h" ||
                                              name.substr(name.size() - 4) == ".hpp")) {
                    score = 1;
                } else if (name.size() >= 3 && name.substr(name.size() - 3) == ".md") {
                    score = 2;
                }
                return score;
            };
            return rank(left) < rank(right);
        });
        for (const auto& entry : ordered) {
            if (excerpts >= kContextMaxExcerpts) {
                truncated = true;
                break;
            }
            if (!fs::is_regular_file(fs::symlink_status(entry, ec)) || excluded_file_name(entry) ||
                credential_name(entry) || !source_like(entry)) {
                continue;
            }
            const auto size = fs::file_size(entry, ec);
            if (ec || size > kFilesMaxBytes) {
                truncated = true;
                continue;
            }
            std::string text;
            if (!read_text(entry, text) || looks_binary(text)) continue;
            const auto lines = split_lines(text);
            const auto rel = relative_display(root_can, entry);
            bool emitted_file = false;
            for (std::size_t i = 0; i < lines.size(); ++i) {
                if (lines[i].find(query_it->second) == std::string::npos) continue;
                if (emitted_file) {
                    truncated = true;
                    break;
                }
                const unsigned line_no = static_cast<unsigned>(i + 1);
                const std::size_t begin = i > kContextExcerptRadius ? i - kContextExcerptRadius : 0;
                const std::size_t end = std::min(lines.size(), i + kContextExcerptRadius + 1);
                if (!append_bounded(payload,
                                    "EXCERPT path=" + rel + " line=" + std::to_string(line_no) + "\n", truncated)) {
                    break;
                }
                for (std::size_t j = begin; j < end; ++j) {
                    if (!append_bounded(payload, "LINE " + std::to_string(j + 1) + " " + lines[j] + "\n", truncated)) {
                        break;
                    }
                }
                ++excerpts;
                emitted_file = true;
                matched_dirs.insert(entry.parent_path().string());
                related.insert(rel);
                if (excerpts >= kContextMaxExcerpts) {
                    truncated = true;
                    break;
                }
            }
        }
        std::size_t related_count = 0;
        const fs::path readme = root_can / "README.md";
        if (fs::is_regular_file(fs::symlink_status(readme, ec))) {
            append_bounded(payload, "RELATED path=README.md reason=project-doc\n", truncated);
            ++related_count;
        }
        for (const auto& entry : entries) {
            if (related_count >= kContextMaxRelated) {
                truncated = true;
                break;
            }
            if (!fs::is_regular_file(fs::symlink_status(entry, ec)) || !source_like(entry)) continue;
            const auto rel = relative_display(root_can, entry);
            if (related.count(rel)) continue;
            if (!matched_dirs.count(entry.parent_path().string())) continue;
            append_bounded(payload, "RELATED path=" + rel + " reason=same-directory\n", truncated);
            ++related_count;
        }
        append_bounded(payload, "MATCHES excerpts=" + std::to_string(excerpts) + "\n", truncated);
        append_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        if (excerpts == 0) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no matching project context";
            held.payload = payload.str();
            held.exit_code = 2;
            return held;
        }
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    return files_error(request.id, "project_context unknown operation");
}

constexpr std::size_t kGitMaxPayload = 6144;
constexpr std::size_t kGitMaxOutput = 65536;
constexpr std::size_t kGitMaxLog = 8;
constexpr std::size_t kGitMaxPaths = 32;
constexpr std::size_t kGitMaxDiffLines = 80;
constexpr unsigned kGitTimeoutMs = 8000;

bool append_git_bounded(std::ostringstream& payload, const std::string& line, bool& truncated) {
    if (payload.tellp() >= 0 && static_cast<std::size_t>(payload.tellp()) + line.size() + 1 > kGitMaxPayload) {
        truncated = true;
        return false;
    }
    payload << line;
    return true;
}

std::string trim_copy(std::string text) {
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) text.pop_back();
    std::size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t')) ++start;
    return text.substr(start);
}

bool hex_revision(const std::string& text) {
    if (text.size() < 4 || text.size() > 40) return false;
    for (char c : text) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    return true;
}

bool allow_revision(const std::string& text) {
    if (text == "HEAD" || text == "WORKTREE" || text == "STAGED") return true;
    if (text.size() >= 6 && text.compare(0, 5, "HEAD~") == 0) {
        if (text.size() > 7) return false;
        for (std::size_t i = 5; i < text.size(); ++i) {
            if (text[i] < '0' || text[i] > '9') return false;
        }
        return true;
    }
    return hex_revision(text);
}

bool hex_object(const std::string& text) {
    if (text.size() < 4 || text.size() > 64) return false;
    for (char c : text) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) return false;
    }
    return true;
}

bool safe_git_path_arg(const std::string& path) {
    if (path.empty() || path.find("..") != std::string::npos) return false;
    if (path[0] == '/' || path[0] == '\\' || path[0] == ':') return false;
    if (path.find(':') != std::string::npos) return false;
    if (path.size() >= 2 && path[1] == ':') return false;
    return true;
}

bool verify_commit_arg(const std::string& text) {
    const std::string suffix = "^{commit}";
    if (text.size() <= suffix.size()) return false;
    if (text.compare(text.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    return allow_revision(text.substr(0, text.size() - suffix.size()));
}

bool optional_git_path_tail(const std::vector<std::string>& args, std::size_t base) {
    if (args.size() == base) return true;
    return args.size() == base + 2 && args[base] == "--" && safe_git_path_arg(args[base + 1]);
}

bool allow_git_inspect(const std::vector<std::string>& args) {
    if (args.empty()) return false;
    if (args == std::vector<std::string>{"rev-parse", "--show-toplevel"} ||
        args == std::vector<std::string>{"rev-parse", "--git-dir"} ||
        args == std::vector<std::string>{"rev-parse", "--git-common-dir"} ||
        args == std::vector<std::string>{"rev-parse", "HEAD"} ||
        args == std::vector<std::string>{"rev-parse", "--is-shallow-repository"} ||
        args == std::vector<std::string>{"symbolic-ref", "-q", "HEAD"} ||
        args == std::vector<std::string>{"status", "--porcelain=v1", "-b", "--untracked-files=normal"} ||
        args == std::vector<std::string>{"status", "--porcelain=v1"} ||
        args == std::vector<std::string>{"log", "-n", "12", "--format=%H%x09%h%x09%s"}) {
        return true;
    }
    if (args.size() == 3 && args[0] == "rev-parse" && args[1] == "--verify" && verify_commit_arg(args[2])) {
        return true;
    }
    if (args.size() == 6 && args[0] == "diff-tree" && args[1] == "--root" && args[2] == "--no-commit-id" &&
        args[3] == "--name-status" && args[4] == "-r" && hex_object(args[5])) {
        return true;
    }
    if (args.size() >= 5 && args[0] == "diff" && args[1] == "--cached" && args[2] == "--name-status" &&
        args[3] == "--no-ext-diff" && args[4] == "--no-textconv") {
        return optional_git_path_tail(args, 5);
    }
    if (args.size() >= 4 && args[0] == "diff" && args[1] == "--name-status" && args[2] == "--no-ext-diff" &&
        args[3] == "--no-textconv") {
        return optional_git_path_tail(args, 4);
    }
    if (args.size() >= 6 && args[0] == "diff" && args[1] == "--cached" && args[2] == "--no-ext-diff" &&
        args[3] == "--no-textconv" && args[4] == "--no-color" && args[5] == "--unified=2") {
        return optional_git_path_tail(args, 6);
    }
    if (args.size() >= 5 && args[0] == "diff" && args[1] == "--no-ext-diff" && args[2] == "--no-textconv" &&
        args[3] == "--no-color" && args[4] == "--unified=2") {
        return optional_git_path_tail(args, 5);
    }
    if (args.size() >= 7 && args[0] == "show" && args[1] == "--no-ext-diff" && args[2] == "--no-textconv" &&
        args[3] == "--no-color" && args[4] == "--unified=2" && args[5] == "--format=" && hex_object(args[6])) {
        return optional_git_path_tail(args, 7);
    }
    return false;
}

constexpr std::size_t kGitMaxOverrides = 128;

std::string path_utf8(const fs::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                      nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    return path.string();
#endif
}

std::string fold_ascii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return text;
}

bool unsafe_git_config_token(const std::string& text) {
    return text.find_first_of("=\n\r") != std::string::npos;
}

bool starts_with_folded(const std::string& key, const char* prefix) {
    const std::string folded = fold_ascii(key);
    const std::string want = prefix;
    return folded.size() >= want.size() && folded.compare(0, want.size(), want) == 0;
}

bool ends_with_folded(const std::string& key, const char* suffix) {
    const std::string folded = fold_ascii(key);
    const std::string want = suffix;
    return folded.size() >= want.size() && folded.compare(folded.size() - want.size(), want.size(), want) == 0;
}

#ifdef _WIN32
std::wstring quote_win_arg(const std::wstring& value) {
    std::wstring out = L"\"";
    for (wchar_t c : value) {
        if (c == L'"') out += L'\\';
        out += c;
    }
    out += L'"';
    return out;
}

std::wstring find_git_exe() {
    const wchar_t* candidates[] = {L"C:\\Program Files\\Git\\bin\\git.exe",
                                   L"C:\\Program Files\\Git\\cmd\\git.exe",
                                   L"C:\\Program Files (x86)\\Git\\bin\\git.exe",
                                   L"C:\\Program Files (x86)\\Git\\cmd\\git.exe"};
    for (const wchar_t* candidate : candidates) {
        const DWORD attr = GetFileAttributesW(candidate);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) return candidate;
    }
    return {};
}

std::wstring env_or_empty(const wchar_t* name) {
    wchar_t buffer[32768];
    const DWORD n = GetEnvironmentVariableW(name, buffer, 32768);
    if (n == 0 || n >= 32768) return {};
    return std::wstring(buffer, n);
}

std::wstring git_environment(const fs::path& root) {
    std::vector<std::wstring> entries;
    const auto add = [&](const std::wstring& key, const std::wstring& value) {
        if (!value.empty()) entries.push_back(key + L"=" + value);
    };
    add(L"SYSTEMROOT", env_or_empty(L"SYSTEMROOT"));
    add(L"WINDIR", env_or_empty(L"WINDIR"));
    add(L"SYSTEMDRIVE", env_or_empty(L"SYSTEMDRIVE"));
    add(L"TEMP", env_or_empty(L"TEMP"));
    add(L"TMP", env_or_empty(L"TMP"));
    std::wstring path = L"C:\\Windows\\System32;C:\\Windows";
    const auto git = find_git_exe();
    if (!git.empty()) {
        const auto slash = git.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path = git.substr(0, slash) + L";" + path;
    }
    add(L"PATH", path);
    add(L"GIT_CONFIG_NOSYSTEM", L"1");
    add(L"GIT_CONFIG_GLOBAL", L"NUL");
    add(L"GIT_OPTIONAL_LOCKS", L"0");
    add(L"GIT_TERMINAL_PROMPT", L"0");
    add(L"GIT_PAGER", L"cat");
    add(L"GIT_NO_LAZY_FETCH", L"1");
    add(L"GIT_DISCOVERY_ACROSS_FILESYSTEM", L"0");
    add(L"GIT_CEILING_DIRECTORIES", root.parent_path().wstring());
    add(L"GCM_INTERACTIVE", L"never");
    std::sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::wstring block;
    for (const auto& entry : entries) {
        block.append(entry);
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

HANDLE open_nul_handle(DWORD access) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
}

bool spawn_git_raw(const fs::path& root, const std::vector<std::string>& git_args, std::string& output,
                   std::string& error, bool& truncated, int& exit_code) {
    truncated = false;
    output.clear();
    exit_code = 1;
    const auto git = find_git_exe();
    if (git.empty()) {
        error = "git executable unavailable";
        return false;
    }
    std::wstring cmd = quote_win_arg(git);
    for (const auto& arg : git_args) {
        cmd.push_back(L' ');
        cmd += quote_win_arg(utf8_to_wide(arg));
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) {
        error = "git pipe failed";
        return false;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE stdin_nul = open_nul_handle(GENERIC_READ);
    HANDLE stderr_nul = open_nul_handle(GENERIC_WRITE);
    if (stdin_nul == INVALID_HANDLE_VALUE || stderr_nul == INVALID_HANDLE_VALUE) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        if (stdin_nul != INVALID_HANDLE_VALUE) CloseHandle(stdin_nul);
        if (stderr_nul != INVALID_HANDLE_VALUE) CloseHandle(stderr_nul);
        error = "git process failed";
        return false;
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        CloseHandle(stdin_nul);
        CloseHandle(stderr_nul);
        error = "git process failed";
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        CloseHandle(job);
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        CloseHandle(stdin_nul);
        CloseHandle(stderr_nul);
        error = "git process failed";
        return false;
    }
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<char> attr_buf(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    HANDLE inherit[3] = {stdin_nul, write_pipe, stderr_nul};
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr,
                                   nullptr)) {
        if (attr_size) DeleteProcThreadAttributeList(attrs);
        CloseHandle(job);
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        CloseHandle(stdin_nul);
        CloseHandle(stderr_nul);
        error = "git process failed";
        return false;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = stdin_nul;
    si.StartupInfo.hStdOutput = write_pipe;
    si.StartupInfo.hStdError = stderr_nul;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};
    std::wstring env = git_environment(root);
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    const BOOL started =
        CreateProcessW(git.c_str(), mutable_cmd.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                       env.data(), root.wstring().c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    CloseHandle(write_pipe);
    CloseHandle(stdin_nul);
    CloseHandle(stderr_nul);
    if (!started) {
        CloseHandle(job);
        CloseHandle(read_pipe);
        error = "git process failed";
        return false;
    }
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        CloseHandle(read_pipe);
        error = "git process failed";
        return false;
    }
    ResumeThread(pi.hThread);
    std::string collected;
    char buffer[1024];
    DWORD got = 0;
    const ULONGLONG started_at = GetTickCount64();
    bool timed_out = false;
    while (true) {
        DWORD avail = 0;
        if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail > 0) {
            if (!ReadFile(read_pipe, buffer, sizeof(buffer), &got, nullptr) || got == 0) break;
            if (collected.size() + got > kGitMaxOutput) {
                collected.append(buffer, kGitMaxOutput - collected.size());
                truncated = true;
                TerminateJobObject(job, 1);
                break;
            }
            collected.append(buffer, got);
            continue;
        }
        const DWORD wait = WaitForSingleObject(pi.hProcess, 20);
        if (wait == WAIT_OBJECT_0) {
            TerminateJobObject(job, 1);
            while (ReadFile(read_pipe, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
                if (collected.size() + got > kGitMaxOutput) {
                    collected.append(buffer, kGitMaxOutput - collected.size());
                    truncated = true;
                    break;
                }
                collected.append(buffer, got);
            }
            break;
        }
        if (GetTickCount64() - started_at > static_cast<ULONGLONG>(kGitTimeoutMs)) {
            timed_out = true;
            TerminateJobObject(job, 1);
            WaitForSingleObject(pi.hProcess, 2000);
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(read_pipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(job);
    if (timed_out) {
        error = "git inspection timed out";
        return false;
    }
    output = collected;
    exit_code = truncated ? 0 : static_cast<int>(code);
    return true;
}
#else
std::string find_git_exe() {
    const char* candidates[] = {"/usr/bin/git", "/usr/local/bin/git"};
    for (const char* candidate : candidates) {
        if (access(candidate, X_OK) == 0) return candidate;
    }
    return {};
}

std::vector<std::string> git_environment(const fs::path& root) {
    return {"PATH=/usr/bin:/bin",
            "GIT_CONFIG_NOSYSTEM=1",
            "GIT_CONFIG_GLOBAL=/dev/null",
            "GIT_OPTIONAL_LOCKS=0",
            "GIT_TERMINAL_PROMPT=0",
            "GIT_PAGER=cat",
            "GIT_NO_LAZY_FETCH=1",
            "GIT_DISCOVERY_ACROSS_FILESYSTEM=0",
            "GIT_CEILING_DIRECTORIES=" + root.parent_path().string(),
            "GCM_INTERACTIVE=never"};
}

bool set_cloexec(int fd) {
    const int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

bool spawn_git_raw(const fs::path& root, const std::vector<std::string>& git_args, std::string& output,
                   std::string& error, bool& truncated, int& exit_code) {
    truncated = false;
    output.clear();
    exit_code = 1;
    const auto git = find_git_exe();
    if (git.empty()) {
        error = "git executable unavailable";
        return false;
    }
    std::vector<std::string> owned;
    owned.push_back(git);
    owned.insert(owned.end(), git_args.begin(), git_args.end());
    std::vector<char*> argv;
    argv.reserve(owned.size() + 1);
    for (auto& item : owned) argv.push_back(item.data());
    argv.push_back(nullptr);
    auto env_owned = git_environment(root);
    std::vector<char*> envp;
    envp.reserve(env_owned.size() + 1);
    for (auto& item : env_owned) envp.push_back(item.data());
    envp.push_back(nullptr);
    int pipes[2] = {-1, -1};
    if (pipe(pipes) != 0) {
        error = "git pipe failed";
        return false;
    }
    if (!set_cloexec(pipes[0]) || !set_cloexec(pipes[1])) {
        close(pipes[0]);
        close(pipes[1]);
        error = "git pipe failed";
        return false;
    }
    const int read_flags = fcntl(pipes[0], F_GETFL);
    if (read_flags >= 0) fcntl(pipes[0], F_SETFL, read_flags | O_NONBLOCK);
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0 || posix_spawnattr_init(&attributes) != 0) {
        close(pipes[0]);
        close(pipes[1]);
        error = "git process failed";
        return false;
    }
    posix_spawn_file_actions_adddup2(&actions, pipes[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclose(&actions, pipes[0]);
    posix_spawn_file_actions_addclose(&actions, pipes[1]);
    long maxfd = sysconf(_SC_OPEN_MAX);
    if (maxfd < 0 || maxfd > 1024) maxfd = 1024;
    for (int fd = 3; fd < static_cast<int>(maxfd); ++fd) {
        if (fd == pipes[0] || fd == pipes[1]) continue;
        if (fcntl(fd, F_GETFD) != -1) posix_spawn_file_actions_addclose(&actions, fd);
    }
    posix_spawnattr_setpgroup(&attributes, 0);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    pid_t child = -1;
    const int spawned = posix_spawn(&child, git.c_str(), &actions, &attributes, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    close(pipes[1]);
    if (spawned != 0 || child < 1) {
        close(pipes[0]);
        error = "git process failed";
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kGitTimeoutMs);
    std::string collected;
    char buffer[1024];
    bool timed_out = false;
    bool exited = false;
    int status = 0;
    while (true) {
        if (!exited) {
            const pid_t waited = waitpid(child, &status, WNOHANG);
            if (waited == child) exited = true;
        }
        const ssize_t got = read(pipes[0], buffer, sizeof(buffer));
        if (got > 0) {
            if (collected.size() + static_cast<std::size_t>(got) > kGitMaxOutput) {
                collected.append(buffer, kGitMaxOutput - collected.size());
                truncated = true;
                break;
            }
            collected.append(buffer, static_cast<std::size_t>(got));
            continue;
        }
        if (got < 0 && errno == EINTR) continue;
        if (exited && (got == 0 || errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            break;
        }
        pollfd pfd{};
        pfd.fd = pipes[0];
        pfd.events = POLLIN;
        poll(&pfd, 1, 20);
    }
    close(pipes[0]);
    kill(-child, SIGKILL);
    while (!exited && waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    if (!exited) waitpid(child, &status, WNOHANG);
    if (timed_out) {
        error = "git inspection timed out";
        return false;
    }
    output = collected;
    if (truncated) exit_code = 0;
    else if (WIFEXITED(status)) exit_code = WEXITSTATUS(status);
    else exit_code = 1;
    return true;
}
#endif

bool collect_git_overrides(const fs::path& root, std::vector<std::string>& overrides, std::string& error) {
    overrides.clear();
#ifdef _WIN32
    const std::string hooks = "core.hooksPath=NUL";
#else
    const std::string hooks = "core.hooksPath=/dev/null";
#endif
    overrides.push_back(hooks);
    overrides.push_back("core.fsmonitor=false");
    overrides.push_back("credential.helper=");
    overrides.push_back("protocol.allow=never");
    overrides.push_back("core.pager=cat");
    overrides.push_back("diff.external=");
    overrides.push_back("core.sshCommand=");
    overrides.push_back("submodule.recurse=false");
    std::string names;
    bool clipped = false;
    int code = 1;
    const std::vector<std::string> list_args{"--no-pager",
                                             "--no-optional-locks",
                                             "-c",
                                             hooks,
                                             "-c",
                                             "core.fsmonitor=false",
                                             "-c",
                                             "alias.config=",
                                             "-C",
                                             path_utf8(root),
                                             "config",
                                             "-z",
                                             "--name-only",
                                             "--get-regexp",
                                             "^(filter\\.|alias\\.|diff\\.|pager\\.|include\\.|includeif\\.|credential\\.helper|core\\.(pager|fsmonitor|hookspath|sshcommand|editor|attributesfile|excludesfile)|sequence\\.editor|gpg\\.program|uploadpack\\.packobjectshook)"};
    if (!spawn_git_raw(root, list_args, names, error, clipped, code) || clipped || (code != 0 && code != 1)) {
        error = "git configuration unreadable";
        return false;
    }
    std::set<std::string> drivers;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= names.size(); ++i) {
        if (i != names.size() && names[i] != '\0') continue;
        if (i == start) {
            start = i + 1;
            continue;
        }
        const std::string key = names.substr(start, i - start);
        start = i + 1;
        if (unsafe_git_config_token(key)) {
            error = "unsupported git configuration name";
            return false;
        }
        if (starts_with_folded(key, "include.") || starts_with_folded(key, "includeif.")) {
            error = "repository include configuration refused";
            return false;
        }
        if (starts_with_folded(key, "filter.") &&
            (ends_with_folded(key, ".clean") || ends_with_folded(key, ".smudge") || ends_with_folded(key, ".process") ||
             ends_with_folded(key, ".required"))) {
            const auto last = key.rfind('.');
            if (last == std::string::npos || last < 8) {
                error = "unsupported git filter name";
                return false;
            }
            drivers.insert(key.substr(0, last));
            continue;
        }
        if (starts_with_folded(key, "alias.") || starts_with_folded(key, "pager.") ||
            fold_ascii(key) == "diff.external" || ends_with_folded(key, ".command") ||
            ends_with_folded(key, ".textconv") || fold_ascii(key) == "credential.helper" ||
            fold_ascii(key) == "core.pager" || fold_ascii(key) == "core.sshcommand" ||
            fold_ascii(key) == "core.editor" || fold_ascii(key) == "core.attributesfile" ||
            fold_ascii(key) == "core.excludesfile" || fold_ascii(key) == "sequence.editor" ||
            fold_ascii(key) == "gpg.program" || fold_ascii(key) == "uploadpack.packobjectshook") {
            overrides.push_back(key + "=");
        }
        if (overrides.size() + drivers.size() * 4 > kGitMaxOverrides) {
            error = "git configuration exceeds inspection limit";
            return false;
        }
    }
    for (const auto& driver : drivers) {
        overrides.push_back(driver + ".clean=");
        overrides.push_back(driver + ".smudge=");
        overrides.push_back(driver + ".process=");
        overrides.push_back(driver + ".required=false");
    }
    return true;
}

bool run_git(const fs::path& root, const std::vector<std::string>& args, std::string& output, std::string& error,
             bool& truncated, int& exit_code) {
    truncated = false;
    output.clear();
    exit_code = 1;
    if (!allow_git_inspect(args)) {
        error = "git inspection refused";
        return false;
    }
    std::vector<std::string> overrides;
    if (!collect_git_overrides(root, overrides, error)) return false;
    std::vector<std::string> git_args{"--no-pager", "--no-optional-locks"};
    for (const auto& item : overrides) {
        git_args.push_back("-c");
        git_args.push_back(item);
    }
    git_args.push_back("-C");
    git_args.push_back(path_utf8(root));
    const bool names_only = std::find(args.begin(), args.end(), "--name-status") != args.end();
    const auto dashes = std::find(args.begin(), args.end(), "--");
    git_args.insert(git_args.end(), args.begin(), dashes);
    if (!args.empty() && args[0] == "status") git_args.push_back("--ignore-submodules=all");
    if (!args.empty() && args[0] == "diff") git_args.push_back("--ignore-submodules=all");
    if (!args.empty() && (args[0] == "diff" || args[0] == "show") && !names_only) {
        git_args.push_back("--");
        if (dashes != args.end() && dashes + 1 != args.end()) {
            git_args.insert(git_args.end(), dashes + 1, args.end());
        } else {
            git_args.push_back(".");
        }
        git_args.push_back(":(exclude,icase,glob)**/.env");
        git_args.push_back(":(exclude,icase,glob)**/.env.*");
        git_args.push_back(":(exclude,icase,glob)**/id_rsa");
        git_args.push_back(":(exclude,icase,glob)**/id_ed25519");
        git_args.push_back(":(exclude,icase,glob)**/id_ecdsa");
        git_args.push_back(":(exclude,icase,glob)**/credentials");
        git_args.push_back(":(exclude,icase,glob)**/credentials.json");
        git_args.push_back(":(exclude,icase,glob)**/.git-credentials");
        git_args.push_back(":(exclude,icase,glob)**/.netrc");
        git_args.push_back(":(exclude,icase,glob)**/.npmrc");
    } else if (dashes != args.end()) {
        git_args.insert(git_args.end(), dashes, args.end());
    }
    return spawn_git_raw(root, git_args, output, error, truncated, exit_code);
}

bool git_text(const fs::path& root, const std::vector<std::string>& args, std::string& output, std::string& error,
              bool& truncated) {
    int exit_code = 1;
    if (!run_git(root, args, output, error, truncated, exit_code)) return false;
    if (exit_code != 0) {
        error = "git inspection failed";
        return false;
    }
    return true;
}

bool confine_git_dir(const fs::path& root, const fs::path& git_dir, std::string& error) {
    fs::path canonical;
    if (!confine_path(root, git_dir, canonical, error)) {
        error = "git directory outside authorised workspace";
        return false;
    }
    if (is_reparse_path(canonical)) {
        error = "reparse point refused";
        return false;
    }
    return true;
}

bool inspect_git_layout(const fs::path& root, fs::path& toplevel, std::string& error, bool& nongit) {
    nongit = false;
    std::error_code ec;
    const auto git_marker = root / ".git";
    if (fs::exists(git_marker, ec) && is_reparse_path(git_marker)) {
        error = "reparse point refused";
        return false;
    }
    if (fs::is_regular_file(fs::symlink_status(git_marker, ec))) {
        std::string text;
        if (!read_text(git_marker, text)) {
            error = "git directory unreadable";
            return false;
        }
        const auto pos = text.find("gitdir:");
        if (pos == std::string::npos) {
            error = "git directory unreadable";
            return false;
        }
        fs::path pointed = trim_copy(text.substr(pos + 7));
        if (pointed.is_relative()) pointed = root / pointed;
        if (!confine_git_dir(root, pointed, error)) return false;
    }
    std::string output;
    bool truncated = false;
    if (!git_text(root, {"rev-parse", "--show-toplevel"}, output, error, truncated)) {
        nongit = true;
        return false;
    }
    toplevel = trim_copy(output);
    fs::path confined;
    if (!confine_path(root, toplevel, confined, error)) {
        error = "repository root outside authorised workspace";
        return false;
    }
    toplevel = confined;
    std::string git_dir;
    if (!git_text(root, {"rev-parse", "--git-dir"}, git_dir, error, truncated)) return false;
    fs::path git_path = trim_copy(git_dir);
    if (git_path.is_relative()) git_path = toplevel / git_path;
    if (!confine_git_dir(root, git_path, error)) return false;
    std::string common;
    if (git_text(root, {"rev-parse", "--git-common-dir"}, common, error, truncated)) {
        fs::path common_path = trim_copy(common);
        if (common_path.is_relative()) common_path = toplevel / common_path;
        if (!confine_git_dir(root, common_path, error)) return false;
    }
    return true;
}

std::string redact_git_path(const std::string& path) {
    if (credential_name(fs::path(path))) return "REDACTED";
    return path;
}

std::string redact_name_status_line(std::string line) {
    const auto tab = line.find('\t');
    if (tab == std::string::npos) return line;
    std::string path = line.substr(tab + 1);
    const auto arrow = path.find(" -> ");
    if (arrow != std::string::npos) {
        return line.substr(0, tab + 1) + redact_git_path(path.substr(0, arrow)) + " -> " +
               redact_git_path(path.substr(arrow + 4));
    }
    return line.substr(0, tab + 1) + redact_git_path(path);
}

bool diff_header_secret(const std::string& line) {
    if (line.compare(0, 11, "diff --git ") != 0) return false;
    std::istringstream in(line.substr(11));
    std::string left;
    std::string right;
    if (!(in >> left >> right)) return false;
    if (left.compare(0, 2, "a/") == 0) left = left.substr(2);
    if (right.compare(0, 2, "b/") == 0) right = right.substr(2);
    return credential_name(fs::path(left)) || credential_name(fs::path(right));
}

void emit_status_paths(std::ostringstream& payload, const std::string& porcelain, bool& truncated, std::size_t& staged,
                       std::size_t& unstaged, std::size_t& untracked) {
    std::istringstream in(porcelain);
    std::string line;
    std::size_t emitted_staged = 0;
    std::size_t emitted_unstaged = 0;
    std::size_t emitted_untracked = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 3 || line.compare(0, 2, "##") == 0) continue;
        const char x = line[0];
        const char y = line[1];
        std::string path = line.substr(3);
        const auto arrow = path.find(" -> ");
        if (arrow != std::string::npos) path = path.substr(arrow + 4);
        path = redact_git_path(path);
        if (x == '?' && y == '?') {
            ++untracked;
            if (emitted_untracked < kGitMaxPaths) {
                append_git_bounded(payload, "UNTRACKED path=" + path + "\n", truncated);
                ++emitted_untracked;
            } else {
                truncated = true;
            }
            continue;
        }
        if (x != ' ' && x != '?') {
            ++staged;
            if (emitted_staged < kGitMaxPaths) {
                append_git_bounded(payload, std::string("STAGED code=") + x + " path=" + path + "\n", truncated);
                ++emitted_staged;
            } else {
                truncated = true;
            }
        }
        if (y != ' ' && y != '?') {
            ++unstaged;
            if (emitted_unstaged < kGitMaxPaths) {
                append_git_bounded(payload, std::string("UNSTAGED code=") + y + " path=" + path + "\n", truncated);
                ++emitted_unstaged;
            } else {
                truncated = true;
            }
        }
    }
}

ExtensionResponse git_workspace_invoke(const ExtensionRequest& request) {
    const auto root_it = request.args.find("root") != request.args.end() ? request.args.find("root")
                                                                        : request.args.find("workspace");
    if (root_it == request.args.end() || root_it->second.empty()) {
        return files_error(request.id, "git_workspace requires root");
    }
    const fs::path root = root_it->second;
    fs::path canonical;
    std::string error;
    if (!confine_path(root, ".", canonical, error)) return files_error(request.id, error);
    const auto path_it = request.args.find("path");
    if (path_it != request.args.end() && !path_it->second.empty()) {
        fs::path confined_path;
        if (!confine_path(root, path_it->second, confined_path, error)) return files_error(request.id, error);
        if (!safe_git_path_arg(path_it->second) || path_it->second.find("..") != std::string::npos) {
            return files_error(request.id, "path outside authorised workspace");
        }
        if (credential_name(fs::path(path_it->second))) {
            return files_error(request.id, "credential path refused");
        }
    }

    fs::path toplevel;
    bool nongit = false;
    if (!inspect_git_layout(canonical, toplevel, error, nongit)) {
        if (nongit) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "not a git repository";
            held.payload = "STATE kind=non-git\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        return files_error(request.id, error);
    }

    bool truncated = false;
    std::string head;
    const bool have_head = git_text(toplevel, {"rev-parse", "HEAD"}, head, error, truncated);
    head = trim_copy(head);
    std::string branch = "HEAD";
    bool detached = false;
    std::string symbolic;
    if (git_text(toplevel, {"symbolic-ref", "-q", "HEAD"}, symbolic, error, truncated)) {
        branch = trim_copy(symbolic);
        if (branch.compare(0, 11, "refs/heads/") == 0) branch = branch.substr(11);
        detached = false;
    } else {
        detached = have_head;
        branch = "HEAD";
    }
    std::string shallow_text;
    bool shallow = false;
    if (git_text(toplevel, {"rev-parse", "--is-shallow-repository"}, shallow_text, error, truncated)) {
        shallow = trim_copy(shallow_text) == "true";
    }
    std::string porcelain;
    if (!git_text(toplevel, {"status", "--porcelain=v1", "-b", "--untracked-files=normal"}, porcelain, error,
                  truncated)) {
        return files_error(request.id, "git status failed");
    }

    auto rev_arg = request.args.find("rev");
    if (rev_arg == request.args.end() || rev_arg->second.empty()) rev_arg = request.args.find("query");
    std::string revision = (rev_arg == request.args.end() || rev_arg->second.empty()) ? "HEAD" : rev_arg->second;
    if (!allow_revision(revision)) return files_error(request.id, "invalid revision");

    if (request.op == "status" || request.op == "identify" || request.op == "changes") {
        std::ostringstream payload;
        append_git_bounded(payload, "REPO root=.\n", truncated);
        append_git_bounded(payload, std::string("BRANCH name=") + branch + "\n", truncated);
        append_git_bounded(payload, std::string("DETACHED ") + (detached ? "yes" : "no") + "\n", truncated);
        append_git_bounded(payload, std::string("SHALLOW ") + (shallow ? "yes" : "no") + "\n", truncated);
        if (!have_head) {
            append_git_bounded(payload, "STATE kind=unborn\n", truncated);
            append_git_bounded(payload, "HEAD id=\n", truncated);
        } else {
            append_git_bounded(payload, "HEAD id=" + head + "\n", truncated);
            append_git_bounded(payload, "HEAD short=" + head.substr(0, std::min<std::size_t>(12, head.size())) + "\n",
                               truncated);
        }
        std::size_t staged = 0;
        std::size_t unstaged = 0;
        std::size_t untracked = 0;
        emit_status_paths(payload, porcelain, truncated, staged, unstaged, untracked);
        const bool clean = staged == 0 && unstaged == 0 && untracked == 0;
        append_git_bounded(payload, std::string("CLEAN ") + (clean ? "yes" : "no") + "\n", truncated);
        append_git_bounded(payload,
                           "COUNTS staged=" + std::to_string(staged) + " unstaged=" + std::to_string(unstaged) +
                               " untracked=" + std::to_string(untracked) + "\n",
                           truncated);
        append_git_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    if (request.op == "log") {
        if (!have_head) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "repository has no commits";
            held.payload = "STATE kind=unborn\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        std::string log;
        if (!git_text(toplevel, {"log", "-n", "12", "--format=%H%x09%h%x09%s"}, log, error, truncated)) {
            return files_error(request.id, "git log failed");
        }
        std::ostringstream payload;
        append_git_bounded(payload, "LOG\n", truncated);
        std::istringstream in(log);
        std::string line;
        std::size_t count = 0;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (count >= kGitMaxLog) {
                truncated = true;
                break;
            }
            append_git_bounded(payload, "COMMIT " + line + "\n", truncated);
            ++count;
        }
        append_git_bounded(payload, "COUNTS commits=" + std::to_string(count) + "\n", truncated);
        append_git_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    if (request.op == "show" || request.op == "diff") {
        const bool worktree = revision == "WORKTREE" || revision == "STAGED";
        if (!worktree) {
            if (!have_head) return files_error(request.id, "invalid revision");
            std::string resolved;
            if (!git_text(toplevel, {"rev-parse", "--verify", revision + "^{commit}"}, resolved, error, truncated)) {
                return files_error(request.id, "invalid revision");
            }
            revision = trim_copy(resolved);
        } else if (!have_head && revision != "WORKTREE" && revision != "STAGED") {
            return files_error(request.id, "invalid revision");
        }
        std::ostringstream payload;
        append_git_bounded(payload, "INSPECT rev=" + revision + "\n", truncated);
        std::string names;
        if (request.op == "show" && !worktree) {
            if (!git_text(toplevel, {"diff-tree", "--root", "--no-commit-id", "--name-status", "-r", revision}, names,
                          error, truncated)) {
                return files_error(request.id, "invalid revision");
            }
        } else if (revision == "STAGED") {
            if (!git_text(toplevel, {"diff", "--cached", "--name-status", "--no-ext-diff", "--no-textconv"}, names, error,
                          truncated)) {
                return files_error(request.id, "git diff failed");
            }
        } else if (revision == "WORKTREE" || request.op == "diff") {
            if (revision == "WORKTREE" || revision == "STAGED") {
                if (!git_text(toplevel, {"diff", "--name-status", "--no-ext-diff", "--no-textconv"}, names, error,
                              truncated)) {
                    return files_error(request.id, "git diff failed");
                }
            } else if (!git_text(toplevel, {"diff-tree", "--root", "--no-commit-id", "--name-status", "-r", revision},
                                 names, error, truncated)) {
                return files_error(request.id, "git diff failed");
            }
        }
        std::istringstream name_in(names);
        std::string line;
        std::size_t files = 0;
        while (std::getline(name_in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            if (files >= kGitMaxPaths) {
                truncated = true;
                break;
            }
            append_git_bounded(payload, "FILE " + redact_name_status_line(line) + "\n", truncated);
            ++files;
        }
        std::vector<std::string> diff_args;
        if (revision == "STAGED") {
            diff_args = {"diff", "--cached", "--no-ext-diff", "--no-textconv", "--no-color", "--unified=2"};
        } else if (revision == "WORKTREE") {
            diff_args = {"diff", "--no-ext-diff", "--no-textconv", "--no-color", "--unified=2"};
        } else {
            diff_args = {"show", "--no-ext-diff", "--no-textconv", "--no-color", "--unified=2", "--format=", revision};
        }
        if (path_it != request.args.end() && !path_it->second.empty()) {
            diff_args.push_back("--");
            diff_args.push_back(path_it->second);
        }
        std::string diff;
        if (!git_text(toplevel, diff_args, diff, error, truncated)) {
            return files_error(request.id, "git diff failed");
        }
        std::istringstream diff_in(diff);
        std::size_t lines = 0;
        bool skip_secret = false;
        while (std::getline(diff_in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.compare(0, 11, "diff --git ") == 0) skip_secret = diff_header_secret(line);
            if (skip_secret) continue;
            if (lines >= kGitMaxDiffLines) {
                truncated = true;
                break;
            }
            if (!append_git_bounded(payload, "DIFF " + line + "\n", truncated)) break;
            ++lines;
        }
        append_git_bounded(payload, "COUNTS files=" + std::to_string(files) + " lines=" + std::to_string(lines) + "\n",
                           truncated);
        append_git_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    return files_error(request.id, "git_workspace unknown operation");
}

constexpr std::size_t kEvidenceMaxPayload = 6144;
constexpr std::size_t kEvidenceMaxVisit = 1024;
constexpr std::size_t kEvidenceMaxFiles = 64;
constexpr std::size_t kEvidenceMaxItems = 24;
constexpr std::uintmax_t kEvidenceMaxBytes = 262144;
constexpr std::int64_t kEvidenceStaleSeconds = 7 * 24 * 60 * 60;

bool append_evidence_bounded(std::ostringstream& payload, const std::string& line, bool& truncated) {
    if (payload.tellp() >= 0 &&
        static_cast<std::size_t>(payload.tellp()) + line.size() + 1 > kEvidenceMaxPayload) {
        truncated = true;
        return false;
    }
    payload << line;
    return true;
}

std::string folded_text(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return text;
}

bool xml_unsafe(const std::string& text) {
    const std::string folded = folded_text(text);
    return folded.find("<!doctype") != std::string::npos || folded.find("<!entity") != std::string::npos ||
           folded.find("<!element") != std::string::npos || folded.find("system \"") != std::string::npos ||
           folded.find("public \"") != std::string::npos;
}

std::string xml_attr(const std::string& tag, const std::string& key) {
    const std::string needle = key + "=\"";
    auto pos = tag.find(needle);
    char quote = '"';
    if (pos == std::string::npos) {
        const std::string alt = key + "='";
        pos = tag.find(alt);
        quote = '\'';
        if (pos == std::string::npos) return {};
        pos += alt.size();
    } else {
        pos += needle.size();
    }
    const auto end = tag.find(quote, pos);
    if (end == std::string::npos) return {};
    return tag.substr(pos, end - pos);
}

std::string xml_inner(const std::string& text, const std::string& open, const std::string& close, std::size_t from) {
    const auto start = text.find(open, from);
    if (start == std::string::npos) return {};
    const auto content = start + open.size();
    const auto end = text.find(close, content);
    if (end == std::string::npos) return {};
    return text.substr(content, end - content);
}

bool read_evidence_file(const fs::path& path, std::string& text, bool& truncated, std::string& error) {
    truncated = false;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "evidence unreadable";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "evidence unreadable";
        return false;
    }
    const auto take = size > kEvidenceMaxBytes ? kEvidenceMaxBytes : size;
    text.assign(static_cast<std::size_t>(take), '\0');
    in.read(text.data(), static_cast<std::streamsize>(take));
    text.resize(static_cast<std::size_t>(in.gcount()));
    truncated = size > kEvidenceMaxBytes;
    return true;
}

bool evidence_name(const fs::path& path) {
    const std::string name = folded_name(path);
    if (name == "test.xml" || name == "lasttest.log" || name == "cmakeerror.log" || name == "cmakeoutput.log" ||
        name == "cmakecache.txt") {
        return true;
    }
    if (name.size() >= 10 && name.compare(name.size() - 10, 10, ".junit.xml") == 0) return true;
    if (name.find("junit") != std::string::npos && name.size() >= 4 &&
        name.compare(name.size() - 4, 4, ".xml") == 0) {
        return true;
    }
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".log") == 0 &&
        (name.find("build") != std::string::npos || name.find("cmake") != std::string::npos ||
         name.find("compile") != std::string::npos || name.find("ctest") != std::string::npos)) {
        return true;
    }
    return false;
}

bool collect_evidence(const fs::path& root, const fs::path& start, std::vector<fs::path>& out, std::string& error,
                      bool& truncated) {
    std::vector<std::pair<fs::path, int>> stack{{start, 0}};
    std::size_t visits = 0;
    while (!stack.empty()) {
        const auto current = stack.back();
        stack.pop_back();
        if (++visits > kEvidenceMaxVisit) {
            truncated = true;
            break;
        }
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(current.first, ec))) continue;
        for (fs::directory_iterator it(current.first, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) {
                error = "directory unreadable";
                return false;
            }
            const auto child = it->path();
            if (is_reparse_path(child) || credential_name(child)) continue;
            const std::string name = folded_name(child);
            if (name == ".git" || name == ".svn" || name == "node_modules" || name == "vendor") continue;
            fs::path confined;
            std::string confine_error;
            if (!confine_path(root, child, confined, confine_error)) continue;
            if (fs::is_directory(fs::symlink_status(child, ec))) {
                if (current.second + 1 < 8) stack.push_back({child, current.second + 1});
                continue;
            }
            if (!fs::is_regular_file(fs::symlink_status(child, ec)) || !evidence_name(child)) continue;
            out.push_back(confined);
            if (out.size() >= kEvidenceMaxFiles) {
                truncated = true;
                std::sort(out.begin(), out.end());
                return true;
            }
        }
    }
    std::sort(out.begin(), out.end());
    return true;
}

std::string evidence_kind(const fs::path& path) {
    const std::string name = folded_name(path);
    if (name == "test.xml") return "ctest-xml";
    if (name.find("junit") != std::string::npos ||
        (name.size() >= 10 && name.compare(name.size() - 10, 10, ".junit.xml") == 0)) {
        return "junit-xml";
    }
    if (name == "lasttest.log") return "ctest-log";
    return "build-log";
}

std::string evidence_freshness(const fs::path& path) {
    const auto stamp = mtime_seconds(path);
    if (stamp <= 0) return "missing-timestamp";
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    if (now > stamp && now - stamp > kEvidenceStaleSeconds) return "stale";
    return "fresh";
}

struct TestCase {
    std::string name;
    std::string status;
    std::string excerpt;
};

bool parse_ctest_xml(const std::string& text, std::vector<TestCase>& tests, std::string& completeness) {
    if (xml_unsafe(text)) {
        completeness = "malformed";
        return false;
    }
    if (text.find("<Site") == std::string::npos && text.find("<Testing") == std::string::npos) {
        completeness = "malformed";
        return false;
    }
    completeness = (text.find("</Site>") == std::string::npos && text.find("</Testing>") == std::string::npos)
                       ? "partial"
                       : "complete";
    std::size_t pos = 0;
    while (tests.size() < 256) {
        const auto start = text.find("<Test ", pos);
        if (start == std::string::npos) break;
        const auto tag_end = text.find('>', start);
        if (tag_end == std::string::npos) {
            completeness = "partial";
            break;
        }
        const std::string tag = text.substr(start, tag_end - start + 1);
        TestCase item;
        item.status = folded_text(xml_attr(tag, "Status"));
        if (item.status == "notrun" || item.status == "skipped") item.status = "skipped";
        const auto block_end = text.find("</Test>", tag_end);
        const std::string block =
            text.substr(tag_end + 1, block_end == std::string::npos ? std::string::npos : block_end - tag_end - 1);
        item.name = trim_copy(xml_inner(block, "<Name>", "</Name>", 0));
        item.excerpt = trim_copy(xml_inner(block, "<Value>", "</Value>", 0));
        if (item.excerpt.size() > 240) item.excerpt.resize(240);
        if (!item.name.empty()) tests.push_back(item);
        if (block_end == std::string::npos) {
            completeness = "partial";
            break;
        }
        pos = block_end + 7;
    }
    return true;
}

bool parse_junit_xml(const std::string& text, std::vector<TestCase>& tests, std::string& completeness) {
    if (xml_unsafe(text)) {
        completeness = "malformed";
        return false;
    }
    if (text.find("<testsuite") == std::string::npos && text.find("<testsuites") == std::string::npos) {
        completeness = "malformed";
        return false;
    }
    completeness = (text.find("</testsuite>") == std::string::npos && text.find("</testsuites>") == std::string::npos)
                       ? "partial"
                       : "complete";
    std::size_t pos = 0;
    while (tests.size() < 256) {
        const auto start = text.find("<testcase", pos);
        if (start == std::string::npos) break;
        const auto tag_end = text.find('>', start);
        if (tag_end == std::string::npos) {
            completeness = "partial";
            break;
        }
        const std::string tag = text.substr(start, tag_end - start + 1);
        TestCase item;
        item.name = xml_attr(tag, "name");
        item.status = "passed";
        const bool self_closing = tag.size() >= 2 && tag[tag.size() - 2] == '/';
        std::size_t block_end = tag_end;
        std::string block;
        if (!self_closing) {
            block_end = text.find("</testcase>", tag_end);
            if (block_end == std::string::npos) {
                completeness = "partial";
                block = text.substr(tag_end + 1);
            } else {
                block = text.substr(tag_end + 1, block_end - tag_end - 1);
            }
        }
        if (block.find("<skipped") != std::string::npos) item.status = "skipped";
        if (block.find("<failure") != std::string::npos || block.find("<error") != std::string::npos) {
            item.status = "failed";
            item.excerpt = xml_attr(block, "message");
            if (item.excerpt.empty()) item.excerpt = trim_copy(xml_inner(block, "<failure>", "</failure>", 0));
            if (item.excerpt.empty()) item.excerpt = trim_copy(xml_inner(block, "<error>", "</error>", 0));
            if (item.excerpt.size() > 240) item.excerpt.resize(240);
        }
        if (!item.name.empty()) tests.push_back(item);
        pos = self_closing ? tag_end + 1 : (block_end == std::string::npos ? text.size() : block_end + 11);
        if (!self_closing && block_end == std::string::npos) break;
    }
    return true;
}

void parse_ctest_log(const std::string& text, std::vector<TestCase>& tests, std::string& completeness) {
    completeness = text.find("End testing:") == std::string::npos ? "partial" : "complete";
    std::istringstream in(text);
    std::string line;
    TestCase current;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto testing = line.find(" Testing: ");
        if (testing != std::string::npos) {
            if (!current.name.empty()) tests.push_back(current);
            current = {};
            current.name = trim_copy(line.substr(testing + 10));
            current.status = "unknown";
            continue;
        }
        if (current.name.empty()) continue;
        if (line.find("Test Passed.") != std::string::npos) current.status = "passed";
        if (line.find("Test Failed.") != std::string::npos) current.status = "failed";
        if (line.find("***Not Run") != std::string::npos || line.find("Test Skipped") != std::string::npos) {
            current.status = "skipped";
        }
        if (current.status == "failed" && current.excerpt.size() < 240 && !line.empty() &&
            line.find("Test Failed.") == std::string::npos) {
            if (!current.excerpt.empty()) current.excerpt += " | ";
            current.excerpt += line;
            if (current.excerpt.size() > 240) current.excerpt.resize(240);
        }
    }
    if (!current.name.empty()) tests.push_back(current);
}

bool parse_diag_line(const std::string& line, std::string& file, std::string& number, std::string& kind) {
    const std::string folded = folded_text(line);
    if (folded.find("no error") != std::string::npos) return false;
    if (folded.find(": error") != std::string::npos || folded.find(" error ") != std::string::npos ||
        folded.find("error c") != std::string::npos || folded.find("fatal error") != std::string::npos) {
        kind = "error";
    } else if (folded.find(": warning") != std::string::npos || folded.find(" warning ") != std::string::npos ||
               folded.find("warning c") != std::string::npos) {
        kind = "warning";
    } else {
        return false;
    }
    const auto msvc = line.find("): ");
    const auto paren = line.find('(');
    if (paren != std::string::npos && msvc != std::string::npos && msvc > paren) {
        file = line.substr(0, paren);
        number = line.substr(paren + 1, msvc - paren - 1);
        const auto comma = number.find(',');
        if (comma != std::string::npos) number = number.substr(0, comma);
        return !file.empty() && !number.empty();
    }
    const auto colon = line.find(':');
    if (colon != std::string::npos) {
        const auto colon2 = line.find(':', colon + 1);
        if (colon2 != std::string::npos) {
            file = line.substr(0, colon);
            number = line.substr(colon + 1, colon2 - colon - 1);
            bool digits = !number.empty();
            for (char c : number) {
                if (c < '0' || c > '9') digits = false;
            }
            if (digits) return true;
        }
    }
    file.clear();
    number.clear();
    return true;
}

bool safe_source_path(const fs::path& root, const std::string& file) {
    if (file.empty() || file.find("..") != std::string::npos) return false;
    fs::path confined;
    std::string error;
    const fs::path requested = fs::path(file).is_absolute() ? fs::path(file) : (root / file);
    return confine_path(root, requested, confined, error);
}

ExtensionResponse build_evidence_invoke(const ExtensionRequest& request) {
    const auto root_it = request.args.find("root") != request.args.end() ? request.args.find("root")
                                                                        : request.args.find("workspace");
    if (root_it == request.args.end() || root_it->second.empty()) {
        return files_error(request.id, "build_evidence requires root");
    }
    const fs::path root = root_it->second;
    const auto path_it = request.args.find("path");
    const fs::path requested = (path_it == request.args.end() || path_it->second.empty())
                                   ? fs::path(".")
                                   : fs::path(path_it->second);
    fs::path canonical;
    std::string error;
    if (!confine_path(root, requested, canonical, error)) return files_error(request.id, error);

    std::vector<fs::path> files;
    bool truncated = false;
    std::error_code ec;
    if (fs::is_regular_file(fs::symlink_status(canonical, ec))) {
        files.push_back(canonical);
    } else if (!collect_evidence(root, canonical, files, error, truncated)) {
        return files_error(request.id, error);
    }
    const auto root_can = fs::weakly_canonical(root);

    if (request.op == "discover") {
        std::ostringstream payload;
        append_evidence_bounded(payload, "DISCOVER count=" + std::to_string(files.size()) + "\n", truncated);
        for (const auto& file : files) {
            const auto rel = relative_display(root_can, file);
            append_evidence_bounded(payload,
                                    "EVIDENCE kind=" + evidence_kind(file) + " path=" + rel +
                                        " mtime=" + std::to_string(mtime_seconds(file)) +
                                        " freshness=" + evidence_freshness(file) + "\n",
                                    truncated);
        }
        if (files.empty()) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no build or test evidence";
            held.payload = "STATE kind=missing\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        append_evidence_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    if (request.op == "summary" || request.op == "failures") {
        std::ostringstream payload;
        std::size_t passed = 0;
        std::size_t failed = 0;
        std::size_t skipped = 0;
        std::size_t unknown = 0;
        std::size_t sources = 0;
        std::size_t emitted = 0;
        bool any_partial = false;
        bool any_malformed = false;
        bool any_stale = false;
        for (const auto& file : files) {
            const std::string kind = evidence_kind(file);
            if (kind == "build-log") continue;
            std::string text;
            bool file_trunc = false;
            if (!read_evidence_file(file, text, file_trunc, error)) continue;
            if (file_trunc) truncated = true;
            if (looks_binary(text)) continue;
            std::vector<TestCase> tests;
            std::string completeness = "complete";
            bool parsed = false;
            if (kind == "ctest-xml") parsed = parse_ctest_xml(text, tests, completeness);
            else if (kind == "junit-xml") parsed = parse_junit_xml(text, tests, completeness);
            else {
                parse_ctest_log(text, tests, completeness);
                parsed = true;
            }
            const auto rel = relative_display(root_can, file);
            if (!parsed || completeness == "malformed") {
                any_malformed = true;
                append_evidence_bounded(payload, "SOURCE path=" + rel + " state=malformed\n", truncated);
                continue;
            }
            if (file_trunc) completeness = "partial";
            if (completeness == "partial") any_partial = true;
            const std::string freshness = evidence_freshness(file);
            if (freshness == "stale") any_stale = true;
            append_evidence_bounded(payload,
                                    "SOURCE path=" + rel + " kind=" + kind + " state=" + completeness +
                                        " freshness=" + freshness + " tests=" + std::to_string(tests.size()) + "\n",
                                    truncated);
            ++sources;
            for (const auto& test : tests) {
                if (test.status == "passed") ++passed;
                else if (test.status == "failed") ++failed;
                else if (test.status == "skipped") ++skipped;
                else ++unknown;
                if (request.op == "failures" && test.status == "failed" && emitted < kEvidenceMaxItems) {
                    append_evidence_bounded(payload,
                                            "FAIL name=" + test.name + " source=" + rel +
                                                (test.excerpt.empty() ? "" : " excerpt=" + test.excerpt) + "\n",
                                            truncated);
                    ++emitted;
                } else if (request.op == "failures" && test.status == "failed") {
                    truncated = true;
                }
                if (request.op == "summary" && test.status == "skipped" && emitted < kEvidenceMaxItems) {
                    append_evidence_bounded(payload, "SKIP name=" + test.name + " source=" + rel + "\n", truncated);
                    ++emitted;
                }
            }
        }
        if (sources == 0 && !any_malformed) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no test evidence";
            held.payload = "STATE kind=missing\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        std::string state = "complete";
        if (any_malformed) state = "malformed";
        else if (any_partial) state = "partial";
        else if (any_stale) state = "stale";
        append_evidence_bounded(payload, "STATE kind=" + state + "\n", truncated);
        append_evidence_bounded(payload,
                                "COUNTS passed=" + std::to_string(passed) + " failed=" + std::to_string(failed) +
                                    " skipped=" + std::to_string(skipped) + " unknown=" + std::to_string(unknown) +
                                    " sources=" + std::to_string(sources) + "\n",
                                truncated);
        append_evidence_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        if (any_malformed && sources == 0) return files_error(request.id, "malformed test evidence");
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    if (request.op == "diagnostics") {
        std::ostringstream payload;
        std::size_t errors = 0;
        std::size_t warnings = 0;
        std::size_t emitted = 0;
        bool any_partial = false;
        bool any_success_marker = false;
        bool saw_log = false;
        for (const auto& file : files) {
            if (evidence_kind(file) != "build-log") continue;
            saw_log = true;
            std::string text;
            bool file_trunc = false;
            if (!read_evidence_file(file, text, file_trunc, error)) continue;
            if (file_trunc) {
                truncated = true;
                any_partial = true;
            }
            if (looks_binary(text)) continue;
            const auto rel = relative_display(root_can, file);
            append_evidence_bounded(payload,
                                    "SOURCE path=" + rel + " freshness=" + evidence_freshness(file) +
                                        (file_trunc ? " state=partial\n" : " state=complete\n"),
                                    truncated);
            const std::string folded = folded_text(text);
            if (folded.find("build succeeded") != std::string::npos ||
                folded.find("ninja: no work to do") != std::string::npos) {
                any_success_marker = true;
            }
            std::istringstream in(text);
            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::string src;
                std::string number;
                std::string kind;
                if (!parse_diag_line(line, src, number, kind)) continue;
                if (kind == "error") ++errors;
                else ++warnings;
                if (emitted >= kEvidenceMaxItems) {
                    truncated = true;
                    continue;
                }
                std::string loc;
                if (!src.empty() && safe_source_path(root, src)) {
                    loc = " file=" + src + " line=" + number;
                }
                append_evidence_bounded(payload, "DIAG kind=" + kind + loc + " text=" + line + "\n", truncated);
                ++emitted;
            }
        }
        if (!saw_log) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no build log evidence";
            held.payload = "STATE kind=missing\nBUILD observed=unknown\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        std::string observed = "unknown";
        if (errors > 0) observed = "failed";
        else if (any_partial) observed = "partial";
        else if (any_success_marker) observed = "succeeded";
        append_evidence_bounded(payload, "BUILD observed=" + observed + "\n", truncated);
        append_evidence_bounded(payload,
                                "COUNTS errors=" + std::to_string(errors) + " warnings=" + std::to_string(warnings) +
                                    "\n",
                                truncated);
        append_evidence_bounded(payload, truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n", truncated);
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    return files_error(request.id, "build_evidence unknown operation");
}

constexpr std::size_t kIntegrityMaxPayload = 8192;
constexpr std::size_t kIntegrityFooterReserve = 512;
constexpr std::size_t kIntegrityMaxVisit = 1024;
constexpr std::size_t kIntegrityMaxPackages = 32;
constexpr std::size_t kIntegrityMaxEntries = 256;
constexpr std::size_t kIntegrityMaxName = 240;
constexpr std::uintmax_t kIntegrityMaxArchive = 8u * 1024u * 1024u;
constexpr std::uintmax_t kIntegrityMaxSidecar = 4096;
constexpr std::uintmax_t kIntegrityMaxText = 65536;
constexpr std::uint32_t kIntegrityMaxUncomp = 16u * 1024u * 1024u;
constexpr std::uint32_t kIntegrityMaxTotalUncomp = 32u * 1024u * 1024u;
constexpr std::uint32_t kIntegrityBombRatio = 100;
constexpr int kIntegrityTimeoutMs = 5000;

struct Sha256Stream {
    std::uint32_t h[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::uint8_t block[64]{};
    std::size_t used = 0;
    std::uint64_t total = 0;

    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void compress(const std::uint8_t* p) {
        static const std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            const int j = i * 4;
            w[i] = (std::uint32_t(p[j]) << 24) | (std::uint32_t(p[j + 1]) << 16) | (std::uint32_t(p[j + 2]) << 8) |
                   p[j + 3];
        }
        for (int i = 16; i < 64; ++i) {
            const auto a = w[i - 15];
            const auto b = w[i - 2];
            w[i] = w[i - 16] + (rotr(a, 7) ^ rotr(a, 18) ^ (a >> 3)) + w[i - 7] +
                   (rotr(b, 17) ^ rotr(b, 19) ^ (b >> 10));
        }
        auto a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], z = h[7];
        for (int i = 0; i < 64; ++i) {
            const auto x = z + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const auto y = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            z = g;
            g = f;
            f = e;
            e = d + x;
            d = c;
            c = b;
            b = a;
            a = x + y;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += z;
    }

    void add(const std::uint8_t* p, std::size_t n) {
        total += n;
        while (n) {
            const auto take = (std::min)(n, 64 - used);
            std::copy(p, p + take, block + used);
            p += take;
            n -= take;
            used += take;
            if (used == 64) {
                compress(block);
                used = 0;
            }
        }
    }

    std::string finish_hex() {
        const std::uint64_t bits = total * 8u;
        const std::uint8_t end = 0x80;
        add(&end, 1);
        const std::uint8_t zero = 0;
        while (used != 56) add(&zero, 1);
        std::uint8_t len[8]{};
        for (int i = 0; i < 8; ++i) len[7 - i] = static_cast<std::uint8_t>(bits >> (i * 8));
        add(len, 8);
        static const char* hex = "0123456789abcdef";
        std::string out(64, '0');
        for (int i = 0; i < 8; ++i) {
            out[i * 8 + 0] = hex[(h[i] >> 28) & 0xf];
            out[i * 8 + 1] = hex[(h[i] >> 24) & 0xf];
            out[i * 8 + 2] = hex[(h[i] >> 20) & 0xf];
            out[i * 8 + 3] = hex[(h[i] >> 16) & 0xf];
            out[i * 8 + 4] = hex[(h[i] >> 12) & 0xf];
            out[i * 8 + 5] = hex[(h[i] >> 8) & 0xf];
            out[i * 8 + 6] = hex[(h[i] >> 4) & 0xf];
            out[i * 8 + 7] = hex[h[i] & 0xf];
        }
        return out;
    }
};

std::uint16_t le16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

bool integrity_timed_out(const std::chrono::steady_clock::time_point& start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() >
           kIntegrityTimeoutMs;
}

bool append_integrity_bounded(std::ostringstream& payload, const std::string& line, bool& truncated) {
    if (payload.tellp() >= 0 &&
        static_cast<std::size_t>(payload.tellp()) + line.size() + 1 > kIntegrityMaxPayload - kIntegrityFooterReserve) {
        truncated = true;
        return false;
    }
    payload << line;
    return true;
}

bool read_bytes_at(const fs::path& path, std::uint64_t offset, std::size_t size, std::vector<std::uint8_t>& out,
                   std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "archive unreadable";
        return false;
    }
    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in) {
        error = "archive seek failed";
        return false;
    }
    out.assign(size, 0);
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    if (static_cast<std::size_t>(in.gcount()) != size) {
        error = "archive truncated";
        return false;
    }
    return true;
}

bool stream_sha256_file(const fs::path& path, std::uintmax_t limit, std::string& hex, std::string& error,
                        const std::chrono::steady_clock::time_point& start) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "file unreadable";
        return false;
    }
    if (size > limit) {
        error = "file exceeds size limit";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "file unreadable";
        return false;
    }
    Sha256Stream sha;
    std::uint8_t buf[65536];
    std::uintmax_t seen = 0;
    while (in) {
        if (integrity_timed_out(start)) {
            error = "integrity inspection timed out";
            return false;
        }
        in.read(reinterpret_cast<char*>(buf), sizeof(buf));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) break;
        seen += got;
        if (seen > limit) {
            error = "file exceeds size limit";
            return false;
        }
        sha.add(buf, got);
    }
    hex = sha.finish_hex();
    return true;
}

bool hex64(const std::string& text) {
    if (text.size() != 64) return false;
    for (char c : text) {
        const bool digit = c >= '0' && c <= '9';
        const bool lower = c >= 'a' && c <= 'f';
        const bool upper = c >= 'A' && c <= 'F';
        if (!digit && !lower && !upper) return false;
    }
    return true;
}

std::string fold_hex(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'F') c = static_cast<char>(c + ('a' - 'A'));
    }
    return text;
}

bool parse_sidecar_digest(const std::string& text, std::string& digest) {
    std::istringstream in(text);
    std::string token;
    if (!(in >> token)) return false;
    token = fold_hex(token);
    if (!hex64(token)) return false;
    digest = token;
    return true;
}

bool sidecar_binds_zip(const std::string& text, const std::string& expected) {
    std::istringstream in(text);
    std::string token;
    std::string name;
    if (!(in >> token)) return false;
    std::getline(in >> std::ws, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ' || name.back() == '\t')) name.pop_back();
    if (!name.empty() && name.front() == '*') name.erase(0, 1);
    if (name.empty()) return false;
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    return fold_ascii(name) == fold_ascii(expected);
}

bool zip_name_unsafe(const std::string& name) {
    if (name.empty() || name.size() > kIntegrityMaxName) return true;
    if (name.find('\0') != std::string::npos) return true;
    if (name[0] == '/' || name[0] == '\\') return true;
    if (name.size() >= 2 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z')) &&
        name[1] == ':') {
        return true;
    }
    std::string folded = name;
    for (char& c : folded) {
        if (c == '\\') c = '/';
    }
    if (folded.find("../") != std::string::npos || folded.find("/..") != std::string::npos || folded == "..") {
        return true;
    }
    return false;
}

std::string zip_name_key(std::string name) {
    for (char& c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c == '\\') c = '/';
    }
    return name;
}

bool integrity_companion_name(const fs::path& path) {
    const std::string name = folded_name(path);
    if (name.size() >= 4 && name.substr(name.size() - 4) == ".zip") return true;
    if (name.size() >= 7 && name.substr(name.size() - 7) == ".sha256") return true;
    return name == "receipt.md" || name == "receipt.txt" || name == "manifest" || name == "manifest.txt" ||
           name == "manifest.json" || name.find("receipt") != std::string::npos;
}

bool collect_integrity(const fs::path& root, const fs::path& start, std::vector<fs::path>& out, std::string& error,
                       bool& truncated) {
    std::vector<std::pair<fs::path, int>> stack{{start, 0}};
    std::size_t visits = 0;
    while (!stack.empty()) {
        const auto current = stack.back();
        stack.pop_back();
        if (++visits > kIntegrityMaxVisit) {
            truncated = true;
            break;
        }
        std::error_code ec;
        if (fs::is_regular_file(fs::symlink_status(current.first, ec))) {
            if (integrity_companion_name(current.first)) out.push_back(current.first);
            continue;
        }
        if (!fs::is_directory(fs::symlink_status(current.first, ec))) continue;
        for (fs::directory_iterator it(current.first, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) {
                error = "directory unreadable";
                return false;
            }
            const auto child = it->path();
            if (is_reparse_path(child) || credential_name(child)) continue;
            const std::string name = folded_name(child);
            if (name == ".git" || name == ".svn" || name == "node_modules" || name == "vendor") continue;
            fs::path confined;
            std::string confine_error;
            if (!confine_path(root, child, confined, confine_error)) continue;
            if (fs::is_directory(fs::symlink_status(child, ec))) {
                if (current.second + 1 < 8) stack.push_back({child, current.second + 1});
                continue;
            }
            if (!fs::is_regular_file(fs::symlink_status(child, ec)) || !integrity_companion_name(child)) continue;
            out.push_back(confined);
            if (out.size() >= kIntegrityMaxPackages * 4) {
                truncated = true;
                std::sort(out.begin(), out.end());
                return true;
            }
        }
    }
    std::sort(out.begin(), out.end());
    return true;
}

struct ZipEntry {
    std::string name;
    std::uint16_t flags = 0;
    std::uint16_t method = 0;
    std::uint32_t crc = 0;
    std::uint32_t compressed = 0;
    std::uint32_t uncompressed = 0;
    std::uint32_t local_offset = 0;
};

struct ZipInspect {
    std::string state = "UNSUPPORTED";
    std::string reason = "malformed zip";
    std::vector<ZipEntry> entries;
    bool unsafe = false;
    bool duplicate = false;
    bool bomb = false;
    bool encrypted = false;
    bool unsupported_method = false;
};

bool inspect_zip(const fs::path& path, ZipInspect& zip, std::string& error,
                 const std::chrono::steady_clock::time_point& start) {
    zip = ZipInspect{};
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        error = "archive unreadable";
        return false;
    }
    if (size > kIntegrityMaxArchive) {
        zip.state = "UNSUPPORTED";
        zip.reason = "archive exceeds size limit";
        return true;
    }
    if (size < 22) {
        zip.reason = "truncated zip";
        return true;
    }
    const std::size_t tail = static_cast<std::size_t>((std::min)(size, static_cast<std::uintmax_t>(65557)));
    std::vector<std::uint8_t> window;
    if (!read_bytes_at(path, size - tail, tail, window, error)) {
        zip.reason = "truncated zip";
        return true;
    }
    int eocd = -1;
    for (int i = static_cast<int>(window.size()) - 22; i >= 0; --i) {
        if (integrity_timed_out(start)) {
            error = "integrity inspection timed out";
            return false;
        }
        if (le32(window.data() + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) {
        zip.reason = "malformed zip";
        return true;
    }
    const auto* rec = window.data() + eocd;
    const std::uint16_t entries = le16(rec + 10);
    const std::uint32_t cd_size = le32(rec + 12);
    const std::uint32_t cd_off = le32(rec + 16);
    if (entries == 0xffffu || cd_size == 0xffffffffu || cd_off == 0xffffffffu) {
        zip.reason = "zip64 unsupported";
        return true;
    }
    if (entries > kIntegrityMaxEntries) {
        zip.state = "UNSUPPORTED";
        zip.reason = "zip entry count exceeds limit";
        zip.bomb = true;
        return true;
    }
    if (static_cast<std::uint64_t>(cd_off) + cd_size > size) {
        zip.reason = "truncated zip";
        return true;
    }
    std::vector<std::uint8_t> cd;
    if (!read_bytes_at(path, cd_off, cd_size, cd, error)) {
        zip.reason = "truncated zip";
        return true;
    }
    std::set<std::string> names;
    std::uint32_t total_uncomp = 0;
    std::size_t cursor = 0;
    for (std::uint16_t i = 0; i < entries; ++i) {
        if (integrity_timed_out(start)) {
            error = "integrity inspection timed out";
            return false;
        }
        if (cursor + 46 > cd.size() || le32(cd.data() + cursor) != 0x02014b50u) {
            zip.reason = "malformed zip";
            return true;
        }
        ZipEntry entry;
        entry.flags = le16(cd.data() + cursor + 8);
        entry.method = le16(cd.data() + cursor + 10);
        entry.crc = le32(cd.data() + cursor + 16);
        entry.compressed = le32(cd.data() + cursor + 20);
        entry.uncompressed = le32(cd.data() + cursor + 24);
        const std::uint16_t nlen = le16(cd.data() + cursor + 28);
        const std::uint16_t xlen = le16(cd.data() + cursor + 30);
        const std::uint16_t clen = le16(cd.data() + cursor + 32);
        entry.local_offset = le32(cd.data() + cursor + 42);
        if (cursor + 46 + nlen + xlen + clen > cd.size()) {
            zip.reason = "truncated zip";
            return true;
        }
        entry.name.assign(reinterpret_cast<const char*>(cd.data() + cursor + 46), nlen);
        cursor += 46u + nlen + xlen + clen;
        if (zip_name_unsafe(entry.name)) zip.unsafe = true;
        const auto key = zip_name_key(entry.name);
        if (!names.insert(key).second) zip.duplicate = true;
        if ((entry.flags & 1u) != 0) zip.encrypted = true;
        if (entry.method != 0 && entry.method != 8) zip.unsupported_method = true;
        if (entry.uncompressed == 0xffffffffu || entry.compressed == 0xffffffffu) {
            zip.reason = "zip64 unsupported";
            return true;
        }
        if (entry.uncompressed > kIntegrityMaxUncomp) zip.bomb = true;
        if (entry.compressed > 0 && entry.uncompressed / entry.compressed > kIntegrityBombRatio &&
            entry.uncompressed > 1024u * 1024u) {
            zip.bomb = true;
        }
        if (total_uncomp > kIntegrityMaxTotalUncomp - (std::min)(entry.uncompressed, kIntegrityMaxTotalUncomp)) {
            zip.bomb = true;
        }
        total_uncomp += entry.uncompressed;
        if (static_cast<std::uint64_t>(entry.local_offset) + 30 > size) {
            zip.reason = "truncated zip";
            return true;
        }
        std::vector<std::uint8_t> local;
        if (!read_bytes_at(path, entry.local_offset, 30, local, error) || le32(local.data()) != 0x04034b50u) {
            zip.reason = "malformed zip";
            return true;
        }
        const std::uint16_t local_nlen = le16(local.data() + 26);
        const std::uint16_t local_xlen = le16(local.data() + 28);
        if (static_cast<std::uint64_t>(entry.local_offset) + 30 + local_nlen + local_xlen + entry.compressed > size) {
            zip.reason = "truncated zip";
            return true;
        }
        zip.entries.push_back(std::move(entry));
    }
    if (zip.unsafe) {
        zip.state = "UNSUPPORTED";
        zip.reason = "unsafe archive path";
        return true;
    }
    if (zip.duplicate) {
        zip.state = "UNSUPPORTED";
        zip.reason = "duplicate archive path";
        return true;
    }
    if (zip.encrypted) {
        zip.state = "UNSUPPORTED";
        zip.reason = "encrypted zip entry";
        return true;
    }
    if (zip.unsupported_method) {
        zip.state = "UNSUPPORTED";
        zip.reason = "unsupported zip compression";
        return true;
    }
    if (zip.bomb) {
        zip.state = "UNSUPPORTED";
        zip.reason = "oversized or suspicious archive declaration";
        return true;
    }
    zip.state = "VERIFIED";
    zip.reason = "zip structure accepted";
    return true;
}

struct BitReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t index = 0;
    std::uint32_t bits = 0;
    int count = 0;

    bool take(int n, std::uint32_t& out) {
        while (count < n) {
            if (index >= size) return false;
            bits |= static_cast<std::uint32_t>(data[index++]) << count;
            count += 8;
        }
        out = bits & ((1u << n) - 1u);
        bits >>= n;
        count -= n;
        return true;
    }
};

struct Huff {
    std::uint16_t count[16]{};
    std::uint16_t symbol[288]{};
};

bool huff_build(Huff& table, const std::uint8_t* lengths, int n) {
    table = Huff{};
    std::uint16_t offs[16]{};
    for (int i = 0; i < n; ++i) {
        if (lengths[i] > 15) return false;
        table.count[lengths[i]]++;
    }
    if (table.count[0] == n) return true;
    int left = 1;
    for (int i = 1; i <= 15; ++i) {
        left <<= 1;
        left -= table.count[i];
        if (left < 0) return false;
    }
    for (int i = 1; i < 15; ++i) offs[i + 1] = static_cast<std::uint16_t>(offs[i] + table.count[i]);
    for (int i = 0; i < n; ++i) {
        if (lengths[i]) table.symbol[offs[lengths[i]]++] = static_cast<std::uint16_t>(i);
    }
    return true;
}

bool huff_decode(BitReader& br, const Huff& table, int& symbol) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= 15; ++len) {
        std::uint32_t bit = 0;
        if (!br.take(1, bit)) return false;
        code |= static_cast<int>(bit);
        const int count = table.count[len];
        if (code - first < count) {
            symbol = table.symbol[index + (code - first)];
            return true;
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return false;
}

bool inflate_raw(const std::vector<std::uint8_t>& in, std::uint32_t expected, std::vector<std::uint8_t>& out) {
    if (expected > kIntegrityMaxText) return false;
    BitReader br;
    br.data = in.data();
    br.size = in.size();
    out.clear();
    out.reserve(expected);
    static const int len_base[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                     31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int dist_base[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                      33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                      1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int dist_extra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        std::uint32_t last = 0;
        std::uint32_t type = 0;
        if (!br.take(1, last) || !br.take(2, type)) return false;
        if (type == 0) {
            br.bits = 0;
            br.count = 0;
            if (br.index + 4 > br.size) return false;
            const std::uint16_t len = le16(br.data + br.index);
            const std::uint16_t nlen = le16(br.data + br.index + 2);
            br.index += 4;
            if (static_cast<std::uint16_t>(~len) != nlen || br.index + len > br.size) return false;
            if (out.size() + len > expected) return false;
            out.insert(out.end(), br.data + br.index, br.data + br.index + len);
            br.index += len;
        } else if (type == 1 || type == 2) {
            Huff lit;
            Huff dist;
            if (type == 1) {
                std::uint8_t lengths[288];
                for (int i = 0; i <= 143; ++i) lengths[i] = 8;
                for (int i = 144; i <= 255; ++i) lengths[i] = 9;
                for (int i = 256; i <= 279; ++i) lengths[i] = 7;
                for (int i = 280; i <= 287; ++i) lengths[i] = 8;
                std::uint8_t dlens[30];
                for (int i = 0; i < 30; ++i) dlens[i] = 5;
                if (!huff_build(lit, lengths, 288) || !huff_build(dist, dlens, 30)) return false;
            } else {
                std::uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.take(5, hlit) || !br.take(5, hdist) || !br.take(4, hclen)) return false;
                hlit += 257;
                hdist += 1;
                hclen += 4;
                static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                std::uint8_t clen[19]{};
                for (std::uint32_t i = 0; i < hclen; ++i) {
                    std::uint32_t v = 0;
                    if (!br.take(3, v)) return false;
                    clen[order[i]] = static_cast<std::uint8_t>(v);
                }
                Huff cl;
                if (!huff_build(cl, clen, 19)) return false;
                std::uint8_t lengths[318]{};
                std::uint32_t filled = 0;
                while (filled < hlit + hdist) {
                    int sym = 0;
                    if (!huff_decode(br, cl, sym)) return false;
                    if (sym < 16) {
                        lengths[filled++] = static_cast<std::uint8_t>(sym);
                    } else if (sym == 16) {
                        if (filled == 0) return false;
                        std::uint32_t rep = 0;
                        if (!br.take(2, rep)) return false;
                        rep += 3;
                        while (rep-- && filled < hlit + hdist) {
                            lengths[filled] = lengths[filled - 1];
                            ++filled;
                        }
                    } else if (sym == 17) {
                        std::uint32_t rep = 0;
                        if (!br.take(3, rep)) return false;
                        rep += 3;
                        while (rep-- && filled < hlit + hdist) lengths[filled++] = 0;
                    } else if (sym == 18) {
                        std::uint32_t rep = 0;
                        if (!br.take(7, rep)) return false;
                        rep += 11;
                        while (rep-- && filled < hlit + hdist) lengths[filled++] = 0;
                    } else {
                        return false;
                    }
                }
                if (!huff_build(lit, lengths, static_cast<int>(hlit)) ||
                    !huff_build(dist, lengths + hlit, static_cast<int>(hdist))) {
                    return false;
                }
            }
            for (;;) {
                int sym = 0;
                if (!huff_decode(br, lit, sym)) return false;
                if (sym < 256) {
                    if (out.size() >= expected) return false;
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    sym -= 257;
                    if (sym < 0 || sym >= 29) return false;
                    std::uint32_t extra = 0;
                    if (len_extra[sym] && !br.take(len_extra[sym], extra)) return false;
                    const int length = len_base[sym] + static_cast<int>(extra);
                    int dsym = 0;
                    if (!huff_decode(br, dist, dsym) || dsym < 0 || dsym >= 30) return false;
                    extra = 0;
                    if (dist_extra[dsym] && !br.take(dist_extra[dsym], extra)) return false;
                    const int distance = dist_base[dsym] + static_cast<int>(extra);
                    if (distance <= 0 || static_cast<std::size_t>(distance) > out.size()) return false;
                    if (out.size() + static_cast<std::size_t>(length) > expected) return false;
                    for (int i = 0; i < length; ++i) out.push_back(out[out.size() - static_cast<std::size_t>(distance)]);
                }
            }
        } else {
            return false;
        }
        if (last) break;
    }
    return out.size() == expected;
}

bool read_zip_text_entry(const fs::path& path, const ZipEntry& entry, std::string& text, std::string& error) {
    if ((entry.method != 0 && entry.method != 8) || entry.uncompressed > kIntegrityMaxText) return false;
    std::vector<std::uint8_t> local;
    if (!read_bytes_at(path, entry.local_offset, 30, local, error)) return false;
    const std::uint16_t nlen = le16(local.data() + 26);
    const std::uint16_t xlen = le16(local.data() + 28);
    std::vector<std::uint8_t> data;
    if (!read_bytes_at(path, entry.local_offset + 30u + nlen + xlen, entry.compressed, data, error)) return false;
    std::vector<std::uint8_t> plain;
    if (entry.method == 0) {
        if (entry.compressed != entry.uncompressed) return false;
        plain = std::move(data);
    } else if (!inflate_raw(data, entry.uncompressed, plain)) {
        return false;
    }
    text.assign(reinterpret_cast<const char*>(plain.data()), plain.size());
    return !looks_binary(text);
}

void collect_identities(const std::string& text, std::set<std::string>& commits, std::set<std::string>& trees) {
    const std::string folded = folded_text(text);
    auto take_hex40 = [&](std::size_t pos, std::set<std::string>& dest) {
        if (pos + 40 > text.size()) return;
        std::string hex = fold_hex(text.substr(pos, 40));
        bool ok = hex.size() == 40;
        for (char c : hex) {
            const bool digit = c >= '0' && c <= '9';
            const bool letter = c >= 'a' && c <= 'f';
            if (!digit && !letter) ok = false;
        }
        if (ok) dest.insert(hex);
    };
    for (const char* key : {"source_head=", "commit=", "head=", "tree="}) {
        std::size_t pos = 0;
        const std::string needle = key;
        while ((pos = folded.find(needle, pos)) != std::string::npos) {
            const auto value = pos + needle.size();
            if (needle == "tree=") take_hex40(value, trees);
            else take_hex40(value, commits);
            pos = value;
        }
    }
}

fs::path sidecar_for(const fs::path& zip) {
    const auto direct = fs::path(zip.string() + ".sha256");
    std::error_code ec;
    if (fs::is_regular_file(direct, ec)) return direct;
    auto alt = zip;
    alt.replace_extension(".sha256");
    if (fs::is_regular_file(alt, ec)) return alt;
    return {};
}

std::string integrity_rank(const std::string& state) {
    if (state == "UNSUPPORTED") return "4";
    if (state == "MISMATCH") return "3";
    if (state == "INCOMPLETE") return "2";
    return "1";
}

std::string worse_state(const std::string& a, const std::string& b) {
    return integrity_rank(a) >= integrity_rank(b) ? a : b;
}

ExtensionResponse integrity_result(const std::string& id, const std::string& state, const std::string& reason,
                                   const std::string& payload) {
    ExtensionResponse response;
    response.id = id;
    response.payload = payload;
    response.detail = reason;
    if (state == "VERIFIED") {
        response.ok = true;
        response.status = "ok";
        response.exit_code = 0;
    } else if (state == "INCOMPLETE") {
        response.status = "held";
        response.exit_code = 2;
    } else {
        response.status = "error";
        response.exit_code = 1;
    }
    return response;
}

bool verify_one_package(const fs::path& root, const fs::path& zip, const std::string& op, std::ostringstream& payload,
                        std::string& state, std::string& reason, bool& truncated, std::string& error,
                        const std::chrono::steady_clock::time_point& start) {
    const auto root_can = fs::weakly_canonical(root);
    const auto rel = relative_display(root_can, zip);
    std::string digest;
    if (!stream_sha256_file(zip, kIntegrityMaxArchive, digest, error, start)) {
        state = error.find("size") != std::string::npos ? "UNSUPPORTED" : "INCOMPLETE";
        reason = error;
        append_integrity_bounded(payload, "PACKAGE path=" + rel + " state=" + state + " reason=" + reason + "\n",
                                 truncated);
        return true;
    }
    append_integrity_bounded(payload, "HASH path=" + rel + " sha256=" + digest + "\n", truncated);

    std::string checksum_state = "INCOMPLETE";
    std::string checksum_reason = "missing checksum sidecar";
    const auto sidecar = sidecar_for(zip);
    if (!sidecar.empty()) {
        std::string side_text;
        bool side_trunc = false;
        std::error_code ec;
        const auto side_size = fs::file_size(sidecar, ec);
        if (ec || side_size > kIntegrityMaxSidecar) {
            checksum_state = "UNSUPPORTED";
            checksum_reason = "checksum sidecar exceeds size limit";
        } else if (!read_evidence_file(sidecar, side_text, side_trunc, error)) {
            checksum_state = "INCOMPLETE";
            checksum_reason = "checksum sidecar unreadable";
        } else {
            std::string declared;
            if (!parse_sidecar_digest(side_text, declared) ||
                !sidecar_binds_zip(side_text, zip.filename().string())) {
                checksum_state = "UNSUPPORTED";
                checksum_reason = "incorrect checksum sidecar";
            } else if (declared != digest) {
                checksum_state = "MISMATCH";
                checksum_reason = "checksum mismatch";
            } else {
                checksum_state = "VERIFIED";
                checksum_reason = "checksum matches archive bytes";
            }
            append_integrity_bounded(payload,
                                     "SIDECAR path=" + relative_display(root_can, sidecar) + " declared=" + declared +
                                         " state=" + checksum_state + "\n",
                                     truncated);
        }
    } else {
        append_integrity_bounded(payload, "SIDECAR path=" + rel + ".sha256 state=INCOMPLETE reason=missing\n",
                                 truncated);
    }

    ZipInspect zipinfo;
    if (!inspect_zip(zip, zipinfo, error, start)) return false;
    append_integrity_bounded(payload,
                             "ZIP path=" + rel + " entries=" + std::to_string(zipinfo.entries.size()) +
                                 " state=" + zipinfo.state + " reason=" + zipinfo.reason + "\n",
                             truncated);
    for (const auto& entry : zipinfo.entries) {
        append_integrity_bounded(payload,
                                 "ENTRY name=" + entry.name + " method=" + std::to_string(entry.method) +
                                     " compressed=" + std::to_string(entry.compressed) +
                                     " uncompressed=" + std::to_string(entry.uncompressed) + "\n",
                                 truncated);
    }

    std::string receipt_state = "INCOMPLETE";
    std::string receipt_reason = "missing receipt or manifest";
    std::set<std::string> commits;
    std::set<std::string> trees;
    bool saw_receipt = false;
    bool unread_receipt = false;
    const fs::path parent = zip.parent_path();
    const char* companions[] = {"receipt.md", "receipt.txt", "manifest.txt", "manifest.json", "manifest"};
    for (const char* name : companions) {
        const auto companion = parent / name;
        std::error_code ec;
        if (!fs::is_regular_file(companion, ec) || is_reparse_path(companion)) continue;
        fs::path confined;
        std::string confine_error;
        if (!confine_path(root, companion, confined, confine_error)) continue;
        std::string text;
        bool file_trunc = false;
        if (!read_evidence_file(confined, text, file_trunc, error) || looks_binary(text)) continue;
        saw_receipt = true;
        collect_identities(text, commits, trees);
        append_integrity_bounded(payload, "RECEIPT path=" + relative_display(root_can, confined) + " source=disk\n",
                                 truncated);
    }
    for (const auto& entry : zipinfo.entries) {
        const auto key = zip_name_key(entry.name);
        const bool named = key.find("manifest") != std::string::npos || key.find("receipt") != std::string::npos ||
                           key.find("evidence-source") != std::string::npos;
        if (!named) continue;
        saw_receipt = true;
        std::string text;
        if (read_zip_text_entry(zip, entry, text, error)) {
            collect_identities(text, commits, trees);
            append_integrity_bounded(payload,
                                     std::string("RECEIPT name=") + entry.name +
                                         (entry.method == 0 ? " source=zip-stored\n" : " source=zip-deflate\n"),
                                     truncated);
        } else {
            unread_receipt = true;
            append_integrity_bounded(payload, "RECEIPT name=" + entry.name + " source=zip content=unread\n", truncated);
        }
    }
    if (commits.size() > 1 || trees.size() > 1) {
        receipt_state = "MISMATCH";
        receipt_reason = "inconsistent receipt or manifest identities";
    } else if (!commits.empty() || !trees.empty()) {
        receipt_state = "VERIFIED";
        receipt_reason = "receipt or manifest identities reported as unverified claims";
    } else if (saw_receipt && unread_receipt) {
        receipt_state = "INCOMPLETE";
        receipt_reason = "receipt or manifest present but contents unread";
    } else if (saw_receipt) {
        receipt_state = "INCOMPLETE";
        receipt_reason = "receipt or manifest present without claimed identities";
    }
    for (const auto& commit : commits) {
        append_integrity_bounded(payload, "CLAIMED commit=" + commit + " verified=no\n", truncated);
    }
    for (const auto& tree : trees) {
        append_integrity_bounded(payload, "CLAIMED tree=" + tree + " verified=no\n", truncated);
    }
    append_integrity_bounded(payload, "RECEIPT state=" + receipt_state + " reason=" + receipt_reason + "\n", truncated);

    std::string package_state = checksum_state;
    std::string package_reason = checksum_reason;
    if (zipinfo.state != "VERIFIED") {
        package_state = worse_state(package_state, zipinfo.state);
        if (integrity_rank(zipinfo.state) >= integrity_rank(checksum_state)) package_reason = zipinfo.reason;
    }
    if (op == "receipt") {
        package_state = receipt_state;
        package_reason = receipt_reason;
    } else if (op == "summary") {
        package_state = worse_state(package_state, receipt_state);
        if (integrity_rank(receipt_state) > integrity_rank(checksum_state) &&
            integrity_rank(receipt_state) >= integrity_rank(zipinfo.state)) {
            package_reason = receipt_reason;
        }
    }
    append_integrity_bounded(payload,
                             "PACKAGE path=" + rel + " state=" + package_state + " reason=" + package_reason +
                                 " checksum=" + checksum_state + " zip=" + zipinfo.state + " receipt=" + receipt_state +
                                 "\n",
                             truncated);
    state = worse_state(state, package_state);
    if (integrity_rank(package_state) >= integrity_rank(state) || reason.empty()) reason = package_reason;
    return true;
}

ExtensionResponse evidence_integrity_invoke(const ExtensionRequest& request) {
    const auto start = std::chrono::steady_clock::now();
    const auto root_it = request.args.find("root") != request.args.end() ? request.args.find("root")
                                                                        : request.args.find("workspace");
    if (root_it == request.args.end() || root_it->second.empty()) {
        return files_error(request.id, "evidence_integrity requires root");
    }
    const fs::path root = root_it->second;
    const auto path_it = request.args.find("path");
    const fs::path requested = (path_it == request.args.end() || path_it->second.empty())
                                   ? fs::path(".")
                                   : fs::path(path_it->second);
    fs::path canonical;
    std::string error;
    if (!confine_path(root, requested, canonical, error)) return files_error(request.id, error);

    std::vector<fs::path> files;
    bool truncated = false;
    std::error_code ec;
    if (fs::is_regular_file(fs::symlink_status(canonical, ec))) {
        files.push_back(canonical);
    } else if (!collect_integrity(root, canonical, files, error, truncated)) {
        return files_error(request.id, error);
    }
    const auto root_can = fs::weakly_canonical(root);

    if (request.op == "discover") {
        std::ostringstream payload;
        std::size_t packages = 0;
        append_integrity_bounded(payload, "DISCOVER\n", truncated);
        for (const auto& file : files) {
            const auto rel = relative_display(root_can, file);
            const std::string name = folded_name(file);
            std::string kind = "companion";
            if (name.size() >= 4 && name.substr(name.size() - 4) == ".zip") {
                kind = "zip";
                ++packages;
            } else if (name.size() >= 7 && name.substr(name.size() - 7) == ".sha256") {
                kind = "sidecar";
            } else if (name.find("receipt") != std::string::npos) {
                kind = "receipt";
            } else if (name.find("manifest") != std::string::npos) {
                kind = "manifest";
            }
            append_integrity_bounded(payload, "PACKAGE kind=" + kind + " path=" + rel + "\n", truncated);
        }
        if (packages == 0) {
            ExtensionResponse held;
            held.id = request.id;
            held.status = "held";
            held.detail = "no evidence packages";
            held.payload = "STATE kind=INCOMPLETE reason=no evidence packages\nTRUNCATED no\n";
            held.exit_code = 2;
            return held;
        }
        payload << "STATE kind=complete packages=" << packages << "\n"
                << (truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n");
        auto response = files_ok(request.id, payload.str());
        if (truncated) response.detail = "completed with truncation";
        return response;
    }

    if (request.op != "verify" && request.op != "receipt" && request.op != "summary") {
        return files_error(request.id, "evidence_integrity unknown operation");
    }

    std::vector<fs::path> zips;
    for (const auto& file : files) {
        const std::string name = folded_name(file);
        if (name.size() >= 4 && name.substr(name.size() - 4) == ".zip") zips.push_back(file);
    }
    if (zips.empty() && fs::is_regular_file(fs::symlink_status(canonical, ec))) zips.push_back(canonical);
    if (zips.empty()) {
        return integrity_result(request.id, "INCOMPLETE", "no evidence packages",
                                "STATE kind=INCOMPLETE reason=no evidence packages\nTRUNCATED no\n");
    }

    std::ostringstream payload;
    std::string state = "VERIFIED";
    std::string reason = "checksum, zip structure and receipt consistent";
    for (const auto& zip : zips) {
        if (integrity_timed_out(start)) return files_error(request.id, "integrity inspection timed out");
        if (!verify_one_package(root, zip, request.op, payload, state, reason, truncated, error, start)) {
            return files_error(request.id, error);
        }
    }
    payload << "STATE kind=" << state << " reason=" << reason << "\n"
            << "NOTE matching SHA-256 proves byte consistency with that checksum, not authorship or "
               "remote publication\n"
            << (truncated ? "TRUNCATED yes\n" : "TRUNCATED no\n");
    auto response = integrity_result(request.id, state, reason, payload.str());
    if (truncated && response.ok) response.detail = "completed with truncation";
    return response;
}

void ensure_builtins() {
    if (!handlers().empty()) return;
    Handler pdf;
    pdf.descriptor.id = kPdfWorkspace;
    pdf.descriptor.name = "PDF workspace";
    pdf.descriptor.description = "Import, list, search and consume local PDFs as untrusted document data.";
    pdf.available = pdf_available;
    pdf.invoke = pdf_invoke;
    handlers().push_back(std::move(pdf));

    Handler notes;
    notes.descriptor.id = kLocalNotes;
    notes.descriptor.name = "Local notes";
    notes.descriptor.description = "Keep short local notes, list them and search their text.";
    notes.available = [] { return true; };
    notes.invoke = notes_invoke;
    handlers().push_back(std::move(notes));

    Handler files;
    files.descriptor.id = kLocalFiles;
    files.descriptor.name = "Local files";
    files.descriptor.description = "List, inspect, read and search files inside an authorised workspace.";
    files.available = [] { return true; };
    files.invoke = local_files_invoke;
    handlers().push_back(std::move(files));

    Handler context;
    context.descriptor.id = kProjectContext;
    context.descriptor.name = "Project context";
    context.descriptor.description = "Assemble bounded source and documentation context from an authorised project.";
    context.available = [] { return true; };
    context.invoke = project_context_invoke;
    handlers().push_back(std::move(context));

    Handler git;
    git.descriptor.id = kGitWorkspace;
    git.descriptor.name = "Git workspace";
    git.descriptor.description = "Inspect an authorised local Git repository without modifying it.";
    git.available = [] { return true; };
    git.invoke = git_workspace_invoke;
    handlers().push_back(std::move(git));

    Handler evidence;
    evidence.descriptor.id = kBuildEvidence;
    evidence.descriptor.name = "Build evidence";
    evidence.descriptor.description = "Inspect existing build and test evidence without running builds or tests.";
    evidence.available = [] { return true; };
    evidence.invoke = build_evidence_invoke;
    handlers().push_back(std::move(evidence));

    Handler integrity;
    integrity.descriptor.id = kEvidenceIntegrity;
    integrity.descriptor.name = "Evidence integrity";
    integrity.descriptor.description =
        "Verify local evidence package bytes, checksums, ZIP structure and receipt identities without publishing.";
    integrity.available = [] { return true; };
    integrity.invoke = evidence_integrity_invoke;
    handlers().push_back(std::move(integrity));
}

Handler* find_handler(const std::string& id) {
    ensure_builtins();
    for (auto& handler : handlers()) {
        if (handler.descriptor.id == id) return &handler;
    }
    return nullptr;
}

ExtensionRecord materialize(const Handler& handler, const std::map<std::string, bool>& enabled) {
    ExtensionRecord record = handler.descriptor;
    record.available = handler.available ? handler.available() : false;
    const auto it = enabled.find(record.id);
    record.enabled = it == enabled.end() ? default_enabled()[record.id] : it->second;
    if (record.id == kOnlineResearch && !record.available) record.availability = "unregistered";
    else record.availability = record.available ? "available" : "held";
    return record;
}

const char* arg_value(int argc, char** argv, const char* name) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == name) return argv[i + 1];
    }
    return nullptr;
}

void print_help() {
    std::cout
        << "nanshe_extension_adapter — nanshe.extensions/1 Core-facing bridge\n"
        << "This wraps the M01 registry. It is not a second framework.\n"
        << "No inference model is loaded. Production PDF intake remains HELD.\n\n"
        << "Usage:\n"
        << "  nanshe_extension_adapter help\n"
        << "  nanshe_extension_adapter list --state <dir>\n"
        << "  nanshe_extension_adapter inspect --state <dir> --id <id>\n"
        << "  nanshe_extension_adapter enable --state <dir> --id <id>\n"
        << "  nanshe_extension_adapter disable --state <dir> --id <id>\n"
        << "  nanshe_extension_adapter invoke --state <dir> --id <id> --op <op> [--workspace <dir>] [--root <dir>] [--path <path>] [--text <text>] [--query <text>] [--rev <rev>] [--start <n>] [--end <n>]\n"
        << "  nanshe_extension_adapter status --state <dir>\n"
        << "  nanshe_extension_adapter demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter files-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter context-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter git-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter git-security-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter evidence-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter integrity-demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter integrity-security-demo --state <dir> --workspace <dir>\n";
}

int cmd_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing adapter workflow\n";
    const auto listed = list_extensions(state);
    std::cout << "LIST count=" << listed.size() << "\n";
    for (const auto& item : listed) {
        std::cout << "EXT id=" << item.id
                  << " available=" << (item.available ? "yes" : "no")
                  << " enabled=" << (item.enabled ? "yes" : "no")
                  << " availability=" << item.availability << "\n";
    }
    ExtensionRequest add;
    add.id = kLocalNotes;
    add.op = "add";
    add.state_dir = state;
    add.args["workspace"] = workspace;
    add.args["text"] = "Willow research note";
    auto added = invoke_extension(add);
    std::cout << render_response(added);
    if (!added.ok) return 1;

    auto disabled = set_extension_enabled(state, kLocalNotes, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    ExtensionRequest list;
    list.id = kLocalNotes;
    list.op = "list";
    list.state_dir = state;
    list.args["workspace"] = workspace;
    auto refused = invoke_extension(list);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;

    auto enabled = set_extension_enabled(state, kLocalNotes, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(list);
    std::cout << render_response(again);
    if (!again.ok) return 1;
    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing local_notes invoke, refuse and re-enable\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

int cmd_files_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing local_files workflow\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::create_directories(root / "src", ec);
    fs::create_directories(root / "docs", ec);
    if (!write_text(root / "src" / "widget.cpp",
                    "// WillowInspect is the authorised demo symbol.\n"
                    "int WillowInspect() { return 1; }\n") ||
        !write_text(root / "src" / "util.cpp",
                    "int WillowInspect();\n"
                    "int UseWidget() { return WillowInspect(); }\n") ||
        !write_text(root / "docs" / "README.md",
                    "WillowInspect is documented here for the local_files demo.\n")) {
        std::cout << "ERROR demo workspace unwritable\n";
        return 1;
    }
    const auto listed_ext = list_extensions(state);
    std::cout << "LIST count=" << listed_ext.size() << "\n";
    for (const auto& item : listed_ext) {
        std::cout << "EXT id=" << item.id
                  << " available=" << (item.available ? "yes" : "no")
                  << " enabled=" << (item.enabled ? "yes" : "no")
                  << " availability=" << item.availability << "\n";
    }

    ExtensionRequest list;
    list.id = kLocalFiles;
    list.op = "list";
    list.state_dir = state;
    list.args["root"] = workspace;
    auto listed = invoke_extension(list);
    std::cout << render_response(listed);
    if (!listed.ok || listed.payload.find("src/widget.cpp") == std::string::npos) return 1;

    ExtensionRequest read;
    read.id = kLocalFiles;
    read.op = "read";
    read.state_dir = state;
    read.args["root"] = workspace;
    read.args["path"] = "src/widget.cpp";
    auto opened = invoke_extension(read);
    std::cout << render_response(opened);
    if (!opened.ok || opened.payload.find("WillowInspect") == std::string::npos) return 1;

    ExtensionRequest search;
    search.id = kLocalFiles;
    search.op = "search";
    search.state_dir = state;
    search.args["root"] = workspace;
    search.args["query"] = "WillowInspect";
    auto found = invoke_extension(search);
    std::cout << render_response(found);
    if (!found.ok || found.payload.find("src/widget.cpp") == std::string::npos ||
        found.payload.find("src/util.cpp") == std::string::npos ||
        found.payload.find("line=") == std::string::npos) {
        return 1;
    }

    ExtensionRequest escape;
    escape.id = kLocalFiles;
    escape.op = "read";
    escape.state_dir = state;
    escape.args["root"] = workspace;
    escape.args["path"] = "../outside.txt";
    auto rejected = invoke_extension(escape);
    std::cout << render_response(rejected);
    if (rejected.ok || rejected.detail.find("outside") == std::string::npos) return 1;

    auto disabled = set_extension_enabled(state, kLocalFiles, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    auto refused = invoke_extension(list);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;

    auto enabled = set_extension_enabled(state, kLocalFiles, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(list);
    std::cout << render_response(again);
    if (!again.ok) return 1;
    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing local_files list, read, search, refuse and re-enable\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

int cmd_context_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing project_context workflow\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::create_directories(root / "src", ec);
    fs::create_directories(root / "docs", ec);
    if (!write_text(root / "CMakeLists.txt", "project(WillowFixture)\nadd_library(widget src/widget.cpp src/util.cpp)\n") ||
        !write_text(root / "README.md", "WillowInspect is the fixture symbol used by project_context.\n") ||
        !write_text(root / "src" / "widget.cpp",
                    "// WillowInspect is the authorised demo symbol.\n"
                    "int WillowInspect() { return 1; }\n") ||
        !write_text(root / "src" / "widget.h", "int WillowInspect();\n") ||
        !write_text(root / "src" / "util.cpp",
                    "int WillowInspect();\n"
                    "int UseWidget() { return WillowInspect(); }\n") ||
        !write_text(root / "docs" / "README.md",
                    "WillowInspect is documented here for the project_context demo.\n")) {
        std::cout << "ERROR demo workspace unwritable\n";
        return 1;
    }
    for (int i = 0; i < 6; ++i) {
        if (!write_text(root / "src" / ("extra" + std::to_string(i) + ".cpp"),
                        "int WillowInspect();\n// extra WillowInspect reference\n")) {
            std::cout << "ERROR demo workspace unwritable\n";
            return 1;
        }
    }

    ExtensionRequest overview;
    overview.id = kProjectContext;
    overview.op = "overview";
    overview.state_dir = state;
    overview.args["root"] = workspace;
    auto viewed = invoke_extension(overview);
    std::cout << render_response(viewed);
    if (!viewed.ok || viewed.payload.find("MANIFEST path=CMakeLists.txt") == std::string::npos ||
        viewed.payload.find("DIR path=src") == std::string::npos) {
        return 1;
    }

    ExtensionRequest lookup;
    lookup.id = kProjectContext;
    lookup.op = "lookup";
    lookup.state_dir = state;
    lookup.args["root"] = workspace;
    lookup.args["query"] = "WillowInspect";
    auto found = invoke_extension(lookup);
    std::cout << render_response(found);
    if (!found.ok || found.payload.find("EXCERPT path=src/widget.cpp") == std::string::npos ||
        found.payload.find("EXCERPT path=") == std::string::npos ||
        found.payload.find("LINE ") == std::string::npos ||
        found.payload.find("TRUNCATED yes") == std::string::npos) {
        return 1;
    }

    ExtensionRequest missing;
    missing.id = kProjectContext;
    missing.op = "lookup";
    missing.state_dir = state;
    missing.args["root"] = workspace;
    missing.args["query"] = "NoSuchSymbolXYZ";
    auto unknown = invoke_extension(missing);
    std::cout << render_response(unknown);
    if (unknown.ok || unknown.status != "held") return 1;

    ExtensionRequest escape;
    escape.id = kProjectContext;
    escape.op = "overview";
    escape.state_dir = state;
    escape.args["root"] = workspace;
    escape.args["path"] = "../outside";
    auto rejected = invoke_extension(escape);
    std::cout << render_response(rejected);
    if (rejected.ok || rejected.detail.find("outside") == std::string::npos) return 1;

    auto disabled = set_extension_enabled(state, kProjectContext, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    auto refused = invoke_extension(overview);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;

    auto enabled = set_extension_enabled(state, kProjectContext, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(overview);
    std::cout << render_response(again);
    if (!again.ok) return 1;
    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing project_context overview, lookup, truncation, refuse and re-enable\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

#ifdef _WIN32
bool run_git_setup(const fs::path& root, const std::vector<std::string>& args) {
    const auto git = find_git_exe();
    if (git.empty()) return false;
    std::wstring cmd = quote_win_arg(git);
    cmd += L" -C " + quote_win_arg(root.wstring());
    for (const auto& arg : args) {
        cmd.push_back(L' ');
        cmd += quote_win_arg(utf8_to_wide(arg));
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');
    if (!CreateProcessW(git.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        root.wstring().c_str(), &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}
#else
bool run_git_setup(const fs::path& root, const std::vector<std::string>& args) {
    const auto git = find_git_exe();
    if (git.empty()) return false;
    std::vector<std::string> owned{git, "-C", root.string()};
    owned.insert(owned.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(owned.size() + 1);
    for (auto& item : owned) argv.push_back(item.data());
    argv.push_back(nullptr);
    pid_t child = -1;
    if (posix_spawn(&child, git.c_str(), nullptr, nullptr, argv.data(), environ) != 0 || child < 1) {
        return false;
    }
    const auto started = std::chrono::steady_clock::now();
    int status = 0;
    while (true) {
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();
        if (elapsed > 15000) {
            kill(child, SIGKILL);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
            return false;
        }
        poll(nullptr, 0, 20);
    }
}
#endif

int cmd_git_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing git_workspace workflow\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    if (!write_text(root / "README.md", "Willow Git fixture\n") ||
        !run_git_setup(root, {"init", "-b", "main"}) ||
        !run_git_setup(root, {"config", "user.name", "Nanshe Fixture"}) ||
        !run_git_setup(root, {"config", "user.email", "nanshe-fixture@local"}) ||
        !run_git_setup(root, {"add", "README.md"}) ||
        !run_git_setup(root, {"commit", "-m", "initial fixture commit"}) ||
        !write_text(root / "src.cpp", "int WillowInspect() { return 1; }\n") ||
        !run_git_setup(root, {"add", "src.cpp"}) ||
        !run_git_setup(root, {"commit", "-m", "add WillowInspect source"})) {
        std::cout << "ERROR demo repository unwritable\n";
        return 1;
    }
    for (int i = 0; i < 10; ++i) {
        if (!write_text(root / ("extra" + std::to_string(i) + ".txt"), "commit " + std::to_string(i) + "\n") ||
            !run_git_setup(root, {"add", "extra" + std::to_string(i) + ".txt"}) ||
            !run_git_setup(root, {"commit", "-m", "extra commit " + std::to_string(i)})) {
            std::cout << "ERROR demo repository unwritable\n";
            return 1;
        }
    }

    ExtensionRequest status;
    status.id = kGitWorkspace;
    status.op = "status";
    status.state_dir = state;
    status.args["root"] = workspace;
    auto identified = invoke_extension(status);
    std::cout << render_response(identified);
    if (!identified.ok || identified.payload.find("BRANCH name=main") == std::string::npos ||
        identified.payload.find("HEAD id=") == std::string::npos ||
        identified.payload.find("CLEAN yes") == std::string::npos) {
        return 1;
    }

    ExtensionRequest log;
    log.id = kGitWorkspace;
    log.op = "log";
    log.state_dir = state;
    log.args["root"] = workspace;
    auto history = invoke_extension(log);
    std::cout << render_response(history);
    if (!history.ok || history.payload.find("COMMIT ") == std::string::npos ||
        history.payload.find("TRUNCATED yes") == std::string::npos) {
        return 1;
    }

    ExtensionRequest show;
    show.id = kGitWorkspace;
    show.op = "show";
    show.state_dir = state;
    show.args["root"] = workspace;
    show.args["rev"] = "HEAD";
    auto inspected = invoke_extension(show);
    std::cout << render_response(inspected);
    if (!inspected.ok || inspected.payload.find("FILE ") == std::string::npos ||
        inspected.payload.find("DIFF ") == std::string::npos) {
        return 1;
    }

    if (!write_text(root / "src.cpp", "int WillowInspect() { return 2; }\n") ||
        !write_text(root / "staged.txt", "staged change\n") ||
        !run_git_setup(root, {"add", "staged.txt"}) ||
        !write_text(root / "untracked.txt", "untracked change\n")) {
        std::cout << "ERROR demo working tree unwritable\n";
        return 1;
    }

    const auto index_path = root / ".git" / "index";
    const auto index_size_before = fs::file_size(index_path, ec);
    const auto index_time_before = fs::last_write_time(index_path, ec);
    std::string head_before;
    bool truncated = false;
    std::string error;
    git_text(root, {"rev-parse", "HEAD"}, head_before, error, truncated);
    std::string porcelain_before;
    git_text(root, {"status", "--porcelain=v1"}, porcelain_before, error, truncated);

    ExtensionRequest changes;
    changes.id = kGitWorkspace;
    changes.op = "changes";
    changes.state_dir = state;
    changes.args["root"] = workspace;
    auto dirty = invoke_extension(changes);
    std::cout << render_response(dirty);
    if (!dirty.ok || dirty.payload.find("STAGED ") == std::string::npos ||
        dirty.payload.find("UNSTAGED ") == std::string::npos ||
        dirty.payload.find("UNTRACKED path=untracked.txt") == std::string::npos ||
        dirty.payload.find("CLEAN no") == std::string::npos) {
        return 1;
    }

    ExtensionRequest diff;
    diff.id = kGitWorkspace;
    diff.op = "diff";
    diff.state_dir = state;
    diff.args["root"] = workspace;
    diff.args["rev"] = "WORKTREE";
    auto excerpt = invoke_extension(diff);
    std::cout << render_response(excerpt);
    if (!excerpt.ok || excerpt.payload.find("DIFF ") == std::string::npos) return 1;

    ExtensionRequest bad;
    bad.id = kGitWorkspace;
    bad.op = "show";
    bad.state_dir = state;
    bad.args["root"] = workspace;
    bad.args["rev"] = "not-a-revision";
    auto invalid = invoke_extension(bad);
    std::cout << render_response(invalid);
    if (invalid.ok || invalid.detail.find("invalid revision") == std::string::npos) return 1;

    ExtensionRequest escape;
    escape.id = kGitWorkspace;
    escape.op = "status";
    escape.state_dir = state;
    escape.args["root"] = workspace;
    escape.args["path"] = "../outside";
    auto rejected = invoke_extension(escape);
    std::cout << render_response(rejected);
    if (rejected.ok || rejected.detail.find("outside") == std::string::npos) return 1;

    const fs::path nongit = fs::path(workspace).parent_path() / "nongit";
    fs::create_directories(nongit, ec);
    ExtensionRequest plain;
    plain.id = kGitWorkspace;
    plain.op = "status";
    plain.state_dir = state;
    plain.args["root"] = nongit.string();
    auto missing = invoke_extension(plain);
    std::cout << render_response(missing);
    if (missing.ok || missing.payload.find("STATE kind=non-git") == std::string::npos) return 1;

    std::string head_after;
    git_text(root, {"rev-parse", "HEAD"}, head_after, error, truncated);
    std::string porcelain_after;
    git_text(root, {"status", "--porcelain=v1"}, porcelain_after, error, truncated);
    const auto index_size_after = fs::file_size(index_path, ec);
    const auto index_time_after = fs::last_write_time(index_path, ec);
    const bool mutated = trim_copy(head_before) != trim_copy(head_after) || porcelain_before != porcelain_after ||
                         index_size_before != index_size_after || index_time_before != index_time_after;
    std::cout << "MUTATION " << (mutated ? "yes" : "no") << "\n";
    if (mutated) return 1;

    if (!run_git_setup(root, {"checkout", "--detach", "HEAD"})) {
        std::cout << "ERROR demo detach failed\n";
        return 1;
    }
    auto detached = invoke_extension(status);
    std::cout << render_response(detached);
    if (!detached.ok || detached.payload.find("DETACHED yes") == std::string::npos) return 1;
    if (!run_git_setup(root, {"checkout", "main"})) {
        std::cout << "ERROR demo reattach failed\n";
        return 1;
    }

    auto disabled = set_extension_enabled(state, kGitWorkspace, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    auto refused = invoke_extension(status);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;
    auto enabled = set_extension_enabled(state, kGitWorkspace, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(status);
    std::cout << render_response(again);
    if (!again.ok) return 1;

    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing git_workspace identify, history, changes, refuse and re-enable\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

void set_process_env(const char* key, const char* value) {
#ifdef _WIN32
    SetEnvironmentVariableA(key, value);
#else
    if (value) setenv(key, value, 1);
    else unsetenv(key);
#endif
}

int cmd_git_security_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin git_workspace security regression\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    const fs::path marker = fs::path(workspace).parent_path() / "filter_ran.txt";
    fs::remove(marker, ec);
    if (!write_text(root / "README.md", "willow\n") || !run_git_setup(root, {"init", "-b", "main"}) ||
        !run_git_setup(root, {"config", "user.name", "Nanshe Fixture"}) ||
        !run_git_setup(root, {"config", "user.email", "nanshe-fixture@local"}) ||
        !run_git_setup(root, {"add", "README.md"}) || !run_git_setup(root, {"commit", "-m", "init"})) {
        std::cout << "ERROR security fixture unwritable\n";
        return 1;
    }
    const std::string marker_git = marker.generic_string();
    if (!write_text(root / ".gitattributes", "* filter=x\n") ||
        !run_git_setup(root, {"config", "filter.x.clean", "echo FILTER_RAN > " + marker_git}) ||
        !run_git_setup(root, {"config", "filter.x.required", "true"}) ||
        !run_git_setup(root, {"add", ".gitattributes"}) || !run_git_setup(root, {"commit", "-m", "attrs"})) {
        std::cout << "ERROR filter fixture unwritable\n";
        return 1;
    }
    fs::remove(marker, ec);
    if (!write_text(root / "README.md", "willow changed\n")) return 1;
    ExtensionRequest status;
    status.id = kGitWorkspace;
    status.op = "status";
    status.state_dir = state;
    status.args["root"] = workspace;
    auto filtered = invoke_extension(status);
    std::cout << render_response(filtered);
    if (!filtered.ok || fs::exists(marker) || filtered.payload.find("FILTER_RAN") != std::string::npos) return 1;

    const std::string secret = "willow-secret-token-m08r1";
    if (!write_text(root / ".env", "SECRET=" + secret + "\n") || !run_git_setup(root, {"add", ".env"}) ||
        !run_git_setup(root, {"commit", "-m", "secret"})) {
        return 1;
    }
    if (!write_text(root / ".env", "SECRET=" + secret + "-changed\n")) return 1;
    ExtensionRequest diff;
    diff.id = kGitWorkspace;
    diff.op = "diff";
    diff.state_dir = state;
    diff.args["root"] = workspace;
    diff.args["rev"] = "WORKTREE";
    auto leaked = invoke_extension(diff);
    std::cout << render_response(leaked);
    if (!leaked.ok || leaked.payload.find(secret) != std::string::npos) return 1;
    ExtensionRequest show;
    show.id = kGitWorkspace;
    show.op = "show";
    show.state_dir = state;
    show.args["root"] = workspace;
    show.args["rev"] = "HEAD";
    auto shown = invoke_extension(show);
    std::cout << render_response(shown);
    if (!shown.ok || shown.payload.find(secret) != std::string::npos) return 1;
    ExtensionRequest secret_path = diff;
    secret_path.args["path"] = ".env";
    auto refused_secret = invoke_extension(secret_path);
    std::cout << render_response(refused_secret);
    if (refused_secret.ok || refused_secret.detail.find("credential") == std::string::npos) return 1;
    ExtensionRequest colon = diff;
    colon.args["path"] = ":/README.md";
    auto refused_colon = invoke_extension(colon);
    std::cout << render_response(refused_colon);
    if (refused_colon.ok) return 1;

    if (!run_git_setup(root, {"config", "alias.diff", "!echo ALIAS_DIFF_RAN"}) ||
        !run_git_setup(root, {"config", "alias.status", "!echo ALIAS_STATUS_RAN"})) {
        return 1;
    }
    auto aliased = invoke_extension(diff);
    std::cout << render_response(aliased);
    if (!aliased.ok || aliased.payload.find("ALIAS_DIFF_RAN") != std::string::npos) return 1;
    auto aliased_status = invoke_extension(status);
    if (!aliased_status.ok || aliased_status.payload.find("ALIAS_STATUS_RAN") != std::string::npos) return 1;

    set_process_env("GIT_TRACE", "1");
    auto traced = invoke_extension(status);
    set_process_env("GIT_TRACE", nullptr);
    std::cout << render_response(traced);
    if (!traced.ok) return 1;
    const fs::path trace_file = fs::path(workspace).parent_path() / "git-trace.txt";
    fs::remove(trace_file, ec);
    set_process_env("GIT_TRACE", trace_file.string().c_str());
    auto traced_file = invoke_extension(status);
    set_process_env("GIT_TRACE", nullptr);
    if (!traced_file.ok || fs::exists(trace_file)) return 1;

    if (!run_git_setup(root, {"config", "filter.x.clean", "sleep 12"})) return 1;
    const auto started = std::chrono::steady_clock::now();
    auto timed = invoke_extension(diff);
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    std::cout << "TIMEOUT_ELAPSED_MS " << elapsed << "\n";
    std::cout << render_response(timed);
    if (!timed.ok || elapsed > 8000) return 1;

    if (!run_git_setup(root, {"config", "diff.algorithm", "bogus"})) return 1;
    auto failed_diff = invoke_extension(diff);
    std::cout << render_response(failed_diff);
    if (failed_diff.ok || (failed_diff.detail.find("git diff failed") == std::string::npos &&
                           failed_diff.detail.find("git status failed") == std::string::npos)) {
        return 1;
    }

    auto disabled = set_extension_enabled(state, kGitWorkspace, false);
    auto refused = invoke_extension(status);
    auto enabled = set_extension_enabled(state, kGitWorkspace, true);
    if (!disabled.ok || refused.status != "refused" || !enabled.ok) return 1;
    std::cout << "DEMO complete git_workspace security regression\n";
    return 0;
}

int cmd_evidence_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing build_evidence workflow\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Testing" / "20261226-1200", ec);
    fs::create_directories(root / "Testing" / "partial", ec);
    fs::create_directories(root / "logs", ec);
    const std::string pass_xml =
        "<?xml version=\"1.0\"?>\n<Site>\n<Testing>\n"
        "<Test Status=\"passed\"><Name>willow.pass</Name><Results><Measurement><Value>ok</Value>"
        "</Measurement></Results></Test>\n"
        "<Test Status=\"notrun\"><Name>willow.skip</Name><Results></Results></Test>\n"
        "</Testing>\n</Site>\n";
    const std::string fail_xml =
        "<?xml version=\"1.0\"?>\n<testsuite tests=\"2\" failures=\"1\" skipped=\"0\">\n"
        "<testcase name=\"willow.ok\" classname=\"willow\"/>\n"
        "<testcase name=\"willow.fail\" classname=\"willow\">"
        "<failure message=\"expected 2\">WillowInspect returned 1</failure></testcase>\n"
        "</testsuite>\n";
    const std::string incomplete = "<?xml version=\"1.0\"?>\n<Site>\n<Testing>\n"
                                   "<Test Status=\"passed\"><Name>willow.partial</Name>\n";
    const std::string malformed =
        "<?xml version=\"1.0\"?>\n<!DOCTYPE foo [<!ENTITY xxe SYSTEM \"file:///etc/passwd\">]>\n"
        "<testsuite><testcase name=\"bad\"/></testsuite>\n";
    std::string oversized(300000, 'x');
    oversized += "\nwidget.cpp(12): error C2065: undeclared identifier\n";
    if (        !write_text(root / "Testing" / "20261226-1200" / "Test.xml", pass_xml) ||
        !write_text(root / "fail.junit.xml", fail_xml) ||
        !write_text(root / "Testing" / "partial" / "Test.xml", incomplete) ||
        !write_text(root / "malformed.junit.xml", malformed) ||
        !write_text(root / "logs" / "build.log",
                    "CMake configure\nwidget.cpp(12): error C2065: undeclared identifier\n"
                    "util.cpp:8:3: warning: unused variable\n") ||
        !write_text(root / "logs" / "partial-build.log", "compiling widget.cpp\nno errors yet\n") ||
        !write_text(root / "logs" / "huge-build.log", oversized)) {
        std::cout << "ERROR demo evidence unwritable\n";
        return 1;
    }
    const auto marker = root / "fail.junit.xml";
    const auto size_before = fs::file_size(marker, ec);
    const auto time_before = fs::last_write_time(marker, ec);

    ExtensionRequest discover;
    discover.id = kBuildEvidence;
    discover.op = "discover";
    discover.state_dir = state;
    discover.args["root"] = workspace;
    auto found = invoke_extension(discover);
    std::cout << render_response(found);
    if (!found.ok || found.payload.find("EVIDENCE ") == std::string::npos ||
        found.payload.find("fail.junit.xml") == std::string::npos) {
        return 1;
    }

    ExtensionRequest summary;
    summary.id = kBuildEvidence;
    summary.op = "summary";
    summary.state_dir = state;
    summary.args["root"] = workspace;
    auto counted = invoke_extension(summary);
    std::cout << render_response(counted);
    if (!counted.ok || counted.payload.find("COUNTS passed=") == std::string::npos ||
        counted.payload.find("failed=") == std::string::npos ||
        counted.payload.find("SKIP name=willow.skip") == std::string::npos ||
        counted.payload.find("state=malformed") == std::string::npos ||
        counted.payload.find("state=partial") == std::string::npos) {
        return 1;
    }

    ExtensionRequest failures;
    failures.id = kBuildEvidence;
    failures.op = "failures";
    failures.state_dir = state;
    failures.args["root"] = workspace;
    auto failed = invoke_extension(failures);
    std::cout << render_response(failed);
    if (!failed.ok || failed.payload.find("FAIL name=willow.fail") == std::string::npos ||
        failed.payload.find("expected 2") == std::string::npos) {
        return 1;
    }

    ExtensionRequest diagnostics;
    diagnostics.id = kBuildEvidence;
    diagnostics.op = "diagnostics";
    diagnostics.state_dir = state;
    diagnostics.args["root"] = workspace;
    auto diags = invoke_extension(diagnostics);
    std::cout << render_response(diags);
    if (!diags.ok || diags.payload.find("DIAG kind=error") == std::string::npos ||
        diags.payload.find("file=widget.cpp") == std::string::npos ||
        diags.payload.find("line=12") == std::string::npos ||
        diags.payload.find("BUILD observed=failed") == std::string::npos ||
        diags.payload.find("TRUNCATED yes") == std::string::npos) {
        return 1;
    }

    ExtensionRequest partial;
    partial.id = kBuildEvidence;
    partial.op = "diagnostics";
    partial.state_dir = state;
    partial.args["root"] = workspace;
    partial.args["path"] = "logs/partial-build.log";
    auto incomplete_log = invoke_extension(partial);
    std::cout << render_response(incomplete_log);
    if (!incomplete_log.ok || incomplete_log.payload.find("BUILD observed=unknown") == std::string::npos) {
        return 1;
    }

    ExtensionRequest bad;
    bad.id = kBuildEvidence;
    bad.op = "summary";
    bad.state_dir = state;
    bad.args["root"] = workspace;
    bad.args["path"] = "malformed.junit.xml";
    auto rejected_xml = invoke_extension(bad);
    std::cout << render_response(rejected_xml);
    if (rejected_xml.ok || rejected_xml.detail.find("malformed") == std::string::npos) return 1;

    ExtensionRequest escape;
    escape.id = kBuildEvidence;
    escape.op = "discover";
    escape.state_dir = state;
    escape.args["root"] = workspace;
    escape.args["path"] = "../outside";
    auto rejected = invoke_extension(escape);
    std::cout << render_response(rejected);
    if (rejected.ok || rejected.detail.find("outside") == std::string::npos) return 1;

    auto disabled = set_extension_enabled(state, kBuildEvidence, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    auto refused = invoke_extension(discover);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;
    auto enabled = set_extension_enabled(state, kBuildEvidence, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(discover);
    std::cout << render_response(again);
    if (!again.ok) return 1;

    const auto size_after = fs::file_size(marker, ec);
    const auto time_after = fs::last_write_time(marker, ec);
    const bool mutated = size_before != size_after || time_before != time_after;
    std::cout << "MUTATION " << (mutated ? "yes" : "no") << "\n";
    if (mutated) return 1;
    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing build_evidence discover, summary, failures, diagnostics and refuse\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

std::uint32_t demo_crc32(const std::string& data) {
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char c : data) {
        crc ^= c;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffffu;
}

void demo_put16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
}

void demo_put32(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xff));
    out.push_back(static_cast<char>((value >> 8) & 0xff));
    out.push_back(static_cast<char>((value >> 16) & 0xff));
    out.push_back(static_cast<char>((value >> 24) & 0xff));
}

struct DemoZipItem {
    std::string name;
    std::string data;
    std::uint32_t declared_uncomp = 0;
};

bool write_demo_zip(const fs::path& path, const std::vector<DemoZipItem>& items) {
    std::string local;
    std::string central;
    std::vector<std::uint32_t> offsets;
    for (const auto& item : items) {
        offsets.push_back(static_cast<std::uint32_t>(local.size()));
        const auto crc = demo_crc32(item.data);
        const auto uncomp = item.declared_uncomp ? item.declared_uncomp : static_cast<std::uint32_t>(item.data.size());
        demo_put32(local, 0x04034b50u);
        demo_put16(local, 20);
        demo_put16(local, 0);
        demo_put16(local, 0);
        demo_put16(local, 0);
        demo_put16(local, 0);
        demo_put32(local, crc);
        demo_put32(local, static_cast<std::uint32_t>(item.data.size()));
        demo_put32(local, uncomp);
        demo_put16(local, static_cast<std::uint16_t>(item.name.size()));
        demo_put16(local, 0);
        local += item.name;
        local += item.data;
        demo_put32(central, 0x02014b50u);
        demo_put16(central, 20);
        demo_put16(central, 20);
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put32(central, crc);
        demo_put32(central, static_cast<std::uint32_t>(item.data.size()));
        demo_put32(central, uncomp);
        demo_put16(central, static_cast<std::uint16_t>(item.name.size()));
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put16(central, 0);
        demo_put32(central, 0);
        demo_put32(central, offsets.back());
        central += item.name;
    }
    std::string eocd;
    demo_put32(eocd, 0x06054b50u);
    demo_put16(eocd, 0);
    demo_put16(eocd, 0);
    demo_put16(eocd, static_cast<std::uint16_t>(items.size()));
    demo_put16(eocd, static_cast<std::uint16_t>(items.size()));
    demo_put32(eocd, static_cast<std::uint32_t>(central.size()));
    demo_put32(eocd, static_cast<std::uint32_t>(local.size()));
    demo_put16(eocd, 0);
    return write_text(path, local + central + eocd);
}

bool write_sidecar_for(const fs::path& zip) {
    std::string hex;
    std::string error;
    if (!stream_sha256_file(zip, kIntegrityMaxArchive, hex, error, std::chrono::steady_clock::now())) return false;
    return write_text(fs::path(zip.string() + ".sha256"), hex + "  " + zip.filename().string() + "\n");
}

int cmd_integrity_security_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin evidence_integrity security regression\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "valid", ec);
    const std::string manifest = "source_head=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n";
    if (!write_demo_zip(root / "valid" / "pkg.zip", {{"manifest.txt", manifest, 0}, {"notes.txt", "willow\n", 0}}) ||
        !write_sidecar_for(root / "valid" / "pkg.zip") ||
        !write_text(root / "valid" / "receipt.md", "commit=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n")) {
        return 1;
    }
    ExtensionRequest verify;
    verify.id = kEvidenceIntegrity;
    verify.op = "verify";
    verify.state_dir = state;
    verify.args["root"] = workspace;
    verify.args["path"] = "valid/pkg.zip";
    auto good = invoke_extension(verify);
    std::cout << render_response(good);
    if (!good.ok || good.payload.find("STATE kind=VERIFIED") == std::string::npos) return 1;

    std::string hex;
    std::string error;
    if (!stream_sha256_file(root / "valid" / "pkg.zip", kIntegrityMaxArchive, hex, error,
                            std::chrono::steady_clock::now())) {
        return 1;
    }
    if (!write_text(root / "valid" / "pkg.zip.sha256", hex + "  other.zip\n")) return 1;
    auto wrong_name = invoke_extension(verify);
    std::cout << render_response(wrong_name);
    if (wrong_name.ok || wrong_name.payload.find("STATE kind=VERIFIED") != std::string::npos) return 1;
    if (!write_text(root / "valid" / "pkg.zip.sha256", hex + "\n")) return 1;
    auto hash_only = invoke_extension(verify);
    std::cout << render_response(hash_only);
    if (hash_only.ok) return 1;
    if (!write_sidecar_for(root / "valid" / "pkg.zip")) return 1;

    const fs::path many = root / "many";
    for (int i = 0; i < 24; ++i) {
        const auto dir = many / ("package-with-a-very-long-directory-name-" + std::to_string(i));
        fs::create_directories(dir, ec);
        fs::copy_file(root / "valid" / "pkg.zip", dir / "pkg.zip", fs::copy_options::overwrite_existing, ec);
        if (!write_sidecar_for(dir / "pkg.zip") ||
            !write_text(dir / "receipt.md", "commit=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n")) {
            return 1;
        }
    }
    if (!write_text(many / "package-with-a-very-long-directory-name-0" / "pkg.zip.sha256", hex + "  other.zip\n")) {
        return 1;
    }
    ExtensionRequest folder;
    folder.id = kEvidenceIntegrity;
    folder.op = "verify";
    folder.state_dir = state;
    folder.args["root"] = workspace;
    folder.args["path"] = "many";
    auto bounded = invoke_extension(folder);
    std::cout << render_response(bounded);
    if (bounded.payload.find("STATE kind=") == std::string::npos ||
        bounded.payload.find("NOTE matching SHA-256") == std::string::npos ||
        bounded.payload.find("TRUNCATED yes") == std::string::npos) {
        return 1;
    }
    if (bounded.ok || bounded.payload.find("STATE kind=VERIFIED") != std::string::npos) return 1;

    auto disabled = set_extension_enabled(state, kEvidenceIntegrity, false);
    auto refused = invoke_extension(verify);
    auto enabled = set_extension_enabled(state, kEvidenceIntegrity, true);
    if (!disabled.ok || refused.status != "refused" || !enabled.ok) return 1;
    std::cout << "DEMO complete evidence_integrity security regression\n";
    return 0;
}

int cmd_integrity_demo(const std::string& state, const std::string& workspace) {
    std::cout << "DEMO begin Core-facing evidence_integrity workflow\n";
    const fs::path root = workspace;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "valid", ec);
    fs::create_directories(root / "tampered", ec);
    fs::create_directories(root / "missing", ec);
    fs::create_directories(root / "wrong", ec);
    fs::create_directories(root / "badzip", ec);
    fs::create_directories(root / "unsafe", ec);
    fs::create_directories(root / "dup", ec);
    fs::create_directories(root / "bomb", ec);
    fs::create_directories(root / "noreceipt", ec);
    fs::create_directories(root / "conflict", ec);

    const std::string manifest = "source_head=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n";
    const std::string receipt = "commit=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n";
    if (!write_demo_zip(root / "valid" / "pkg.zip", {{"manifest.txt", manifest, 0}, {"notes.txt", "willow\n", 0}}) ||
        !write_sidecar_for(root / "valid" / "pkg.zip") ||
        !write_text(root / "valid" / "receipt.md", receipt) ||
        !write_demo_zip(root / "tampered" / "pkg.zip", {{"manifest.txt", manifest, 0}}) ||
        !write_sidecar_for(root / "tampered" / "pkg.zip") ||
        !write_demo_zip(root / "missing" / "pkg.zip", {{"notes.txt", "willow\n", 0}}) ||
        !write_demo_zip(root / "wrong" / "pkg.zip", {{"notes.txt", "willow\n", 0}}) ||
        !write_text(root / "wrong" / "pkg.zip.sha256", "not-a-digest\n") ||
        !write_text(root / "badzip" / "pkg.zip", "this is not a zip archive") ||
        !write_sidecar_for(root / "badzip" / "pkg.zip") ||
        !write_demo_zip(root / "unsafe" / "pkg.zip", {{"../escape.txt", "nope\n", 0}}) ||
        !write_sidecar_for(root / "unsafe" / "pkg.zip") ||
        !write_demo_zip(root / "dup" / "pkg.zip", {{"same.txt", "one\n", 0}, {"same.txt", "two\n", 0}}) ||
        !write_sidecar_for(root / "dup" / "pkg.zip") ||
        !write_demo_zip(root / "bomb" / "pkg.zip", {{"huge.txt", "tiny\n", 20u * 1024u * 1024u}}) ||
        !write_sidecar_for(root / "bomb" / "pkg.zip") ||
        !write_demo_zip(root / "noreceipt" / "pkg.zip", {{"notes.txt", "willow\n", 0}}) ||
        !write_sidecar_for(root / "noreceipt" / "pkg.zip") ||
        !write_demo_zip(root / "conflict" / "pkg.zip", {{"manifest.txt", manifest, 0}}) ||
        !write_sidecar_for(root / "conflict" / "pkg.zip") ||
        !write_text(root / "conflict" / "receipt.md", "commit=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n")) {
        std::cout << "ERROR demo integrity fixtures unwritable\n";
        return 1;
    }
    {
        std::ifstream in(root / "valid" / "pkg.zip", std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (bytes.size() < 12 || !write_text(root / "badzip" / "trunc.zip", bytes.substr(0, bytes.size() / 2)) ||
            !write_sidecar_for(root / "badzip" / "trunc.zip")) {
            std::cout << "ERROR truncated fixture unwritable\n";
            return 1;
        }
    }
    {
        std::fstream tamper(root / "tampered" / "pkg.zip", std::ios::binary | std::ios::in | std::ios::out);
        tamper.seekp(12);
        tamper.put('Z');
    }

    const auto marker = root / "valid" / "pkg.zip";
    const auto size_before = fs::file_size(marker, ec);
    const auto time_before = fs::last_write_time(marker, ec);

    ExtensionRequest discover;
    discover.id = kEvidenceIntegrity;
    discover.op = "discover";
    discover.state_dir = state;
    discover.args["root"] = workspace;
    auto found = invoke_extension(discover);
    std::cout << render_response(found);
    if (!found.ok || found.payload.find("kind=zip") == std::string::npos ||
        found.payload.find("valid/pkg.zip") == std::string::npos) {
        return 1;
    }

    auto invoke_pkg = [&](const char* op, const char* path) {
        ExtensionRequest request;
        request.id = kEvidenceIntegrity;
        request.op = op;
        request.state_dir = state;
        request.args["root"] = workspace;
        request.args["path"] = path;
        auto response = invoke_extension(request);
        std::cout << render_response(response);
        return response;
    };

    auto valid = invoke_pkg("verify", "valid/pkg.zip");
    if (!valid.ok || valid.payload.find("STATE kind=VERIFIED") == std::string::npos ||
        valid.payload.find("CLAIMED commit=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == std::string::npos) {
        return 1;
    }
    auto valid_receipt = invoke_pkg("receipt", "valid/pkg.zip");
    if (!valid_receipt.ok || valid_receipt.payload.find("CLAIMED commit=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") ==
                                 std::string::npos) {
        return 1;
    }
    auto tampered = invoke_pkg("verify", "tampered/pkg.zip");
    if (tampered.ok || tampered.payload.find("STATE kind=MISMATCH") == std::string::npos) return 1;
    auto missing = invoke_pkg("verify", "missing/pkg.zip");
    if (missing.ok || missing.payload.find("STATE kind=INCOMPLETE") == std::string::npos) return 1;
    auto wrong = invoke_pkg("verify", "wrong/pkg.zip");
    if (wrong.ok || wrong.payload.find("incorrect checksum") == std::string::npos) return 1;
    auto malformed = invoke_pkg("verify", "badzip/pkg.zip");
    if (malformed.ok || malformed.payload.find("STATE kind=UNSUPPORTED") == std::string::npos) return 1;
    auto truncated_zip = invoke_pkg("verify", "badzip/trunc.zip");
    if (truncated_zip.ok || truncated_zip.payload.find("STATE kind=UNSUPPORTED") == std::string::npos) return 1;
    auto unsafe = invoke_pkg("verify", "unsafe/pkg.zip");
    if (unsafe.ok || unsafe.payload.find("unsafe archive path") == std::string::npos) return 1;
    auto dup = invoke_pkg("verify", "dup/pkg.zip");
    if (dup.ok || dup.payload.find("duplicate archive path") == std::string::npos) return 1;
    auto bomb = invoke_pkg("verify", "bomb/pkg.zip");
    if (bomb.ok || bomb.payload.find("oversized or suspicious") == std::string::npos) return 1;
    auto noreceipt = invoke_pkg("receipt", "noreceipt/pkg.zip");
    if (noreceipt.ok || noreceipt.payload.find("STATE kind=INCOMPLETE") == std::string::npos) return 1;
    auto conflict = invoke_pkg("summary", "conflict/pkg.zip");
    if (conflict.ok || conflict.payload.find("STATE kind=MISMATCH") == std::string::npos) return 1;

    ExtensionRequest escape;
    escape.id = kEvidenceIntegrity;
    escape.op = "discover";
    escape.state_dir = state;
    escape.args["root"] = workspace;
    escape.args["path"] = "../outside";
    auto rejected = invoke_extension(escape);
    std::cout << render_response(rejected);
    if (rejected.ok || rejected.detail.find("outside") == std::string::npos) return 1;

    auto disabled = set_extension_enabled(state, kEvidenceIntegrity, false);
    std::cout << render_response(disabled);
    if (!disabled.ok) return 1;
    auto refused = invoke_extension(discover);
    std::cout << render_response(refused);
    if (refused.ok || refused.status != "refused") return 1;
    auto enabled = set_extension_enabled(state, kEvidenceIntegrity, true);
    std::cout << render_response(enabled);
    if (!enabled.ok) return 1;
    auto again = invoke_extension(discover);
    std::cout << render_response(again);
    if (!again.ok) return 1;

    const auto size_after = fs::file_size(marker, ec);
    const auto time_after = fs::last_write_time(marker, ec);
    const bool mutated = size_before != size_after || time_before != time_after;
    std::cout << "MUTATION " << (mutated ? "yes" : "no") << "\n";
    if (mutated) return 1;
    std::cout << status_text(state);
    std::cout << "DEMO complete Core-facing evidence_integrity discover, verify, receipt and refuse\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

} // namespace

bool register_extension(const ExtensionRecord& descriptor, AvailabilityFn available, InvokeFn invoke) {
    if (descriptor.id.empty() || !invoke) return false;
    ensure_builtins();
    if (descriptor.id == kPdfWorkspace || descriptor.id == kLocalNotes || descriptor.id == kLocalFiles ||
        descriptor.id == kProjectContext || descriptor.id == kGitWorkspace ||
        descriptor.id == kBuildEvidence || descriptor.id == kEvidenceIntegrity) {
        return false;
    }
    for (auto& handler : handlers()) {
        if (handler.descriptor.id == descriptor.id) {
            handler.descriptor = descriptor;
            handler.available = std::move(available);
            handler.invoke = std::move(invoke);
            return true;
        }
    }
    handlers().push_back({descriptor, std::move(available), std::move(invoke)});
    return true;
}

std::vector<ExtensionRecord> list_extensions(const std::string& state_dir) {
    ensure_builtins();
    std::map<std::string, bool> enabled;
    load_enabled(state_dir, enabled);
    std::vector<ExtensionRecord> out;
    for (const auto& handler : handlers()) out.push_back(materialize(handler, enabled));
    if (!find_handler(kOnlineResearch)) {
        ExtensionRecord reserved;
        reserved.id = kOnlineResearch;
        reserved.name = "Online research";
        reserved.description = "Reserved Claudia registration slot for automatic search, read and cited answer.";
        reserved.available = false;
        reserved.enabled = enabled[kOnlineResearch];
        reserved.availability = "unregistered";
        out.push_back(reserved);
    }
    return out;
}

bool inspect_extension(const std::string& state_dir, const std::string& id, ExtensionRecord& out) {
    for (const auto& item : list_extensions(state_dir)) {
        if (item.id == id) {
            out = item;
            return true;
        }
    }
    return false;
}

ExtensionResponse set_extension_enabled(const std::string& state_dir, const std::string& id, bool enabled) {
    ExtensionResponse response;
    response.id = id;
    ExtensionRecord info;
    if (!inspect_extension(state_dir, id, info)) {
        response.status = "error";
        response.detail = "unknown extension";
        return response;
    }
    std::map<std::string, bool> flags;
    if (!load_enabled(state_dir, flags)) {
        response.status = "error";
        response.detail = "extension state unreadable";
        return response;
    }
    flags[id] = enabled;
    if (!persist_enabled(state_dir, flags)) {
        response.status = "error";
        response.detail = "extension state persist failed";
        return response;
    }
    response.ok = true;
    response.status = "ok";
    response.detail = enabled ? "enabled" : "disabled";
    response.exit_code = 0;
    return response;
}

ExtensionResponse invoke_extension(const ExtensionRequest& request) {
    ExtensionResponse response;
    response.id = request.id;
    if (request.contract != kContract) {
        response.status = "error";
        response.detail = "unsupported contract";
        return response;
    }
    ExtensionRecord info;
    if (!inspect_extension(request.state_dir, request.id, info)) {
        response.status = "error";
        response.detail = "unknown extension";
        return response;
    }
    if (!info.enabled) {
        response.status = "refused";
        response.detail = "extension disabled";
        response.exit_code = 2;
        return response;
    }
    if (!info.available) {
        response.status = "held";
        response.detail = info.availability == "unregistered" ? "extension unregistered" : "extension unavailable";
        response.exit_code = 2;
        return response;
    }
    Handler* handler = find_handler(request.id);
    if (!handler || !handler->invoke) {
        response.status = "held";
        response.detail = "extension unregistered";
        response.exit_code = 2;
        return response;
    }
    return handler->invoke(request);
}

std::string status_text(const std::string& state_dir) {
    std::ostringstream out;
    out << kContract << "\n";
    for (const auto& item : list_extensions(state_dir)) {
        out << "id=" << item.id
            << " available=" << (item.available ? "yes" : "no")
            << " enabled=" << (item.enabled ? "yes" : "no")
            << " availability=" << item.availability << "\n";
    }
    return out.str();
}

std::string render_response(const ExtensionResponse& response) {
    std::ostringstream out;
    out << response.contract << "\n"
        << "ok=" << (response.ok ? "yes" : "no") << "\n"
        << "status=" << response.status << "\n"
        << "id=" << response.id << "\n"
        << "detail=" << response.detail << "\n"
        << "exit_code=" << response.exit_code << "\n";
    if (!response.payload.empty()) out << "payload:\n" << response.payload;
    return out.str();
}

int run_extension_adapter(int argc, char** argv) {
    if (argc < 2) {
        print_help();
        return 1;
    }
    const std::string cmd = argv[1];
    if (cmd == "help" || cmd == "--help") {
        print_help();
        return 0;
    }
    const char* state = arg_value(argc, argv, "--state");
    if (cmd == "demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_demo(state, workspace);
    }
    if (cmd == "files-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_files_demo(state, workspace);
    }
    if (cmd == "context-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_context_demo(state, workspace);
    }
    if (cmd == "git-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_git_demo(state, workspace);
    }
    if (cmd == "git-security-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_git_security_demo(state, workspace);
    }
    if (cmd == "evidence-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_evidence_demo(state, workspace);
    }
    if (cmd == "integrity-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_integrity_demo(state, workspace);
    }
    if (cmd == "integrity-security-demo") {
        const char* workspace = arg_value(argc, argv, "--workspace");
        if (!state || !workspace) {
            print_help();
            return 1;
        }
        return cmd_integrity_security_demo(state, workspace);
    }
    if (!state) {
        print_help();
        return 1;
    }
    if (cmd == "list") {
        const auto listed = list_extensions(state);
        std::cout << "LIST count=" << listed.size() << "\n";
        for (const auto& item : listed) {
            std::cout << "EXT id=" << item.id
                      << " available=" << (item.available ? "yes" : "no")
                      << " enabled=" << (item.enabled ? "yes" : "no")
                      << " availability=" << item.availability << "\n";
        }
        return 0;
    }
    if (cmd == "status") {
        const std::string text = status_text(state);
        std::cout << text;
        write_text(fs::path(state) / "extensions.status", text);
        return 0;
    }
    const char* id = arg_value(argc, argv, "--id");
    if (!id) {
        print_help();
        return 1;
    }
    if (cmd == "inspect") {
        ExtensionRecord info;
        if (!inspect_extension(state, id, info)) {
            std::cout << render_response(ExtensionResponse{kContract, false, "error", id, "unknown extension", {}, 1});
            return 1;
        }
        std::cout << "EXT id=" << info.id
                  << " available=" << (info.available ? "yes" : "no")
                  << " enabled=" << (info.enabled ? "yes" : "no")
                  << " availability=" << info.availability << "\n";
        return 0;
    }
    if (cmd == "enable") {
        const auto result = set_extension_enabled(state, id, true);
        std::cout << render_response(result);
        return result.exit_code;
    }
    if (cmd == "disable") {
        const auto result = set_extension_enabled(state, id, false);
        std::cout << render_response(result);
        return result.exit_code;
    }
    if (cmd == "invoke") {
        ExtensionRequest request;
        request.id = id;
        request.state_dir = state;
        const char* op = arg_value(argc, argv, "--op");
        if (op) request.op = op;
        const char* workspace = arg_value(argc, argv, "--workspace");
        const char* root = arg_value(argc, argv, "--root");
        const char* path = arg_value(argc, argv, "--path");
        const char* text = arg_value(argc, argv, "--text");
        const char* query = arg_value(argc, argv, "--query");
        const char* rev = arg_value(argc, argv, "--rev");
        const char* start = arg_value(argc, argv, "--start");
        const char* end = arg_value(argc, argv, "--end");
        if (workspace) request.args["workspace"] = workspace;
        if (root) request.args["root"] = root;
        if (path) request.args["path"] = path;
        if (text) request.args["text"] = text;
        if (query) request.args["query"] = query;
        if (rev) request.args["rev"] = rev;
        if (start) request.args["start"] = start;
        if (end) request.args["end"] = end;
        const auto result = invoke_extension(request);
        std::cout << render_response(result);
        return result.exit_code;
    }
    print_help();
    return 1;
}

} // namespace nanshe::extensions
