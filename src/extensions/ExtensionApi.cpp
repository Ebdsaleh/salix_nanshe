#include "ExtensionApi.h"
#ifdef _WIN32
#include <datapacket/windows/research/ExtensionHost.h>
#include <windows.h>
#endif
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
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
    return {{kPdfWorkspace, true}, {kLocalNotes, true}, {kOnlineResearch, false}};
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
    const char* order[] = {kPdfWorkspace, kLocalNotes, kOnlineResearch};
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
        << "  nanshe_extension_adapter invoke --state <dir> --id <id> --op <op> [--workspace <dir>] [--text <text>] [--query <text>]\n"
        << "  nanshe_extension_adapter status --state <dir>\n"
        << "  nanshe_extension_adapter demo --state <dir> --workspace <dir>\n";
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

} // namespace

bool register_extension(const ExtensionRecord& descriptor, AvailabilityFn available, InvokeFn invoke) {
    if (descriptor.id.empty() || !invoke) return false;
    ensure_builtins();
    if (descriptor.id == kPdfWorkspace || descriptor.id == kLocalNotes) return false;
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
        const char* text = arg_value(argc, argv, "--text");
        const char* query = arg_value(argc, argv, "--query");
        if (workspace) request.args["workspace"] = workspace;
        if (text) request.args["text"] = text;
        if (query) request.args["query"] = query;
        const auto result = invoke_extension(request);
        std::cout << render_response(result);
        return result.exit_code;
    }
    print_help();
    return 1;
}

} // namespace nanshe::extensions
