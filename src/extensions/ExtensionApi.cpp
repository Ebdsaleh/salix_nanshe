#include "ExtensionApi.h"
#ifdef _WIN32
#include <datapacket/windows/research/ExtensionHost.h>
#include <windows.h>
#endif
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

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
    return {{kPdfWorkspace, true}, {kLocalNotes, true}, {kOnlineResearch, false}, {kLocalFiles, true}};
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
    const char* order[] = {kPdfWorkspace, kLocalNotes, kOnlineResearch, kLocalFiles};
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
    return name == ".env" || name == "id_rsa" || name == "id_ed25519" || name == "credentials" ||
           name == "credentials.json" || name == ".git-credentials";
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

bool collect_entries(const fs::path& root, const fs::path& start, std::vector<fs::path>& out, std::string& error) {
    std::vector<std::pair<fs::path, int>> stack{{start, 0}};
    std::size_t visits = 0;
    while (!stack.empty()) {
        const auto current = stack.back();
        stack.pop_back();
        if (++visits > kFilesMaxVisit) {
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
            fs::path confined;
            std::string confine_error;
            if (!confine_path(root, child, confined, confine_error)) continue;
            out.push_back(confined);
            if (out.size() > kFilesMaxList) {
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
        << "  nanshe_extension_adapter invoke --state <dir> --id <id> --op <op> [--workspace <dir>] [--root <dir>] [--path <path>] [--text <text>] [--query <text>] [--start <n>] [--end <n>]\n"
        << "  nanshe_extension_adapter status --state <dir>\n"
        << "  nanshe_extension_adapter demo --state <dir> --workspace <dir>\n"
        << "  nanshe_extension_adapter files-demo --state <dir> --workspace <dir>\n";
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

} // namespace

bool register_extension(const ExtensionRecord& descriptor, AvailabilityFn available, InvokeFn invoke) {
    if (descriptor.id.empty() || !invoke) return false;
    ensure_builtins();
    if (descriptor.id == kPdfWorkspace || descriptor.id == kLocalNotes || descriptor.id == kLocalFiles) return false;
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
        const char* start = arg_value(argc, argv, "--start");
        const char* end = arg_value(argc, argv, "--end");
        if (workspace) request.args["workspace"] = workspace;
        if (root) request.args["root"] = root;
        if (path) request.args["path"] = path;
        if (text) request.args["text"] = text;
        if (query) request.args["query"] = query;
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
