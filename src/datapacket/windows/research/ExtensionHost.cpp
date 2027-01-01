#ifdef _WIN32
#include "ExtensionHost.h"
#include "PdfOperator.h"
#include "PdfiumExtract.h"
#include <windows.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace nanshe::win_research {
namespace {

constexpr const char* kPdfId = "pdf_workspace";
constexpr const char* kNotesId = "local_notes";

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

std::wstring join_path(const std::wstring& dir, const wchar_t* name) {
    if (dir.empty()) return name;
    if (dir.back() == L'\\' || dir.back() == L'/') return dir + name;
    return dir + L"\\" + name;
}

bool ensure_dir(const std::wstring& path) {
    if (path.empty()) return false;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool write_text(const std::wstring& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

bool read_text(const std::wstring& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

const wchar_t* arg_value(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == name) return argv[i + 1];
    }
    return nullptr;
}

struct EnableState {
    bool pdf_workspace = true;
    bool local_notes = true;
    std::vector<std::pair<std::string, int>> extras;
};

bool load_state(const std::wstring& state_dir, EnableState& state) {
    state = EnableState{};
    std::string text;
    if (!read_text(join_path(state_dir, L"extensions.txt"), text)) return true;
    std::istringstream in(text);
    std::string magic;
    if (!(in >> magic) || magic != "NSEXT1") return false;
    std::string id;
    int enabled = 1;
    while (in >> id >> enabled) {
        if (id == kPdfId) state.pdf_workspace = enabled != 0;
        else if (id == kNotesId) state.local_notes = enabled != 0;
        else state.extras.push_back({id, enabled != 0 ? 1 : 0});
    }
    return true;
}

bool persist_state(const std::wstring& state_dir, const EnableState& state) {
    if (!ensure_dir(state_dir)) return false;
    std::ostringstream out;
    out << "NSEXT1\n"
        << kPdfId << " " << (state.pdf_workspace ? 1 : 0) << "\n"
        << kNotesId << " " << (state.local_notes ? 1 : 0) << "\n";
    for (const auto& extra : state.extras) out << extra.first << " " << extra.second << "\n";
    return write_text(join_path(state_dir, L"extensions.txt"), out.str());
}

bool pdf_available() {
    return pdfium_compiled() && pdfium_runtime_opt_in();
}

ExtensionInfo make_pdf(const EnableState& state) {
    ExtensionInfo info;
    info.id = kPdfId;
    info.name = "PDF workspace";
    info.description = "Import, list, search and consume local PDFs as untrusted document data.";
    info.available = pdf_available();
    info.enabled = state.pdf_workspace;
    info.availability = info.available ? "available" : "held";
    return info;
}

ExtensionInfo make_notes(const EnableState& state) {
    ExtensionInfo info;
    info.id = kNotesId;
    info.name = "Local notes";
    info.description = "Keep short local notes, list them and search their text.";
    info.available = true;
    info.enabled = state.local_notes;
    info.availability = "available";
    return info;
}

bool known_id(const std::string& id) {
    return id == kPdfId || id == kNotesId;
}

struct Note {
    unsigned index = 0;
    std::string text;
};

bool load_notes(const std::wstring& workspace, std::vector<Note>& notes) {
    notes.clear();
    std::string text;
    if (!read_text(join_path(workspace, L"notes.txt"), text)) return true;
    std::istringstream in(text);
    std::string magic;
    if (!(in >> magic) || magic != "NSNOTE1") return false;
    std::string key;
    while (in >> key) {
        if (key != "NOTE") {
            std::string skip;
            std::getline(in, skip);
            continue;
        }
        Note note;
        in >> note.index;
        std::getline(in >> std::ws, note.text);
        notes.push_back(std::move(note));
    }
    return true;
}

bool persist_notes(const std::wstring& workspace, const std::vector<Note>& notes) {
    if (!ensure_dir(workspace)) return false;
    std::ostringstream out;
    out << "NSNOTE1\n";
    for (const auto& note : notes) {
        out << "NOTE " << note.index << " " << note.text << "\n";
    }
    return write_text(join_path(workspace, L"notes.txt"), out.str());
}

int invoke_notes(int argc, wchar_t** argv) {
    int start = 0;
    if (argc > 0 && std::wstring(argv[0]) == L"--") start = 1;
    if (argc - start < 1) {
        std::cout << "ERROR local_notes requires add, list or search\n";
        return 1;
    }
    const std::wstring op = argv[start];
    const wchar_t* workspace = arg_value(argc, argv, L"--workspace");
    if (!workspace) {
        std::cout << "ERROR local_notes requires --workspace\n";
        return 1;
    }
    std::vector<Note> notes;
    if (!load_notes(workspace, notes)) {
        std::cout << "ERROR local_notes workspace unreadable\n";
        return 1;
    }
    if (op == L"add") {
        const wchar_t* text = arg_value(argc, argv, L"--text");
        if (!text || std::wstring(text).empty()) {
            std::cout << "ERROR local_notes add requires --text\n";
            return 1;
        }
        Note note;
        note.index = static_cast<unsigned>(notes.size());
        note.text = wide_to_utf8(text);
        notes.push_back(note);
        if (!persist_notes(workspace, notes)) {
            std::cout << "ERROR local_notes persist failed\n";
            return 1;
        }
        std::cout << "NOTE added index=" << note.index << " text=" << note.text << "\n";
        return 0;
    }
    if (op == L"list") {
        std::cout << "NOTES count=" << notes.size() << "\n";
        for (const auto& note : notes) {
            std::cout << "NOTE " << note.index << " " << note.text << "\n";
        }
        return 0;
    }
    if (op == L"search") {
        const wchar_t* query = arg_value(argc, argv, L"--query");
        if (!query || std::wstring(query).empty()) {
            std::cout << "ERROR local_notes search requires --query\n";
            return 1;
        }
        const std::string needle = wide_to_utf8(query);
        int matches = 0;
        for (const auto& note : notes) {
            if (note.text.find(needle) != std::string::npos) {
                std::cout << "MATCH note=" << note.index << " text=" << note.text << "\n";
                ++matches;
            }
        }
        std::cout << "SEARCH matches=" << matches << " query=" << needle << "\n";
        return matches > 0 ? 0 : 2;
    }
    std::cout << "ERROR local_notes unknown operation\n";
    return 1;
}

int invoke_pdf(int argc, wchar_t** argv) {
    std::vector<std::wstring> owned;
    owned.emplace_back(L"nanshe_windows_pdf_operator");
    int start = 0;
    if (argc > 0 && std::wstring(argv[0]) == L"--") start = 1;
    for (int i = start; i < argc; ++i) owned.emplace_back(argv[i]);
    if (owned.size() < 2) {
        std::cout << "ERROR pdf_workspace requires an operator command\n";
        return 1;
    }
    std::vector<wchar_t*> forwarded;
    forwarded.reserve(owned.size());
    for (auto& arg : owned) forwarded.push_back(arg.data());
    return run_pdf_operator(static_cast<int>(forwarded.size()), forwarded.data());
}

void print_help() {
    std::cout
        << "nanshe_windows_extension_host — trusted built-in Nanshe extensions\n"
        << "No downloaded plugins. No network listener. No inference model is loaded.\n"
        << "Production PDF intake remains HELD. NANSHE_ENABLE_PDFIUM stays OFF by default.\n"
        << "PDF text is untrusted document content and never executable authority.\n\n"
        << "Usage:\n"
        << "  nanshe_windows_extension_host help\n"
        << "  nanshe_windows_extension_host list --state <dir>\n"
        << "  nanshe_windows_extension_host inspect --state <dir> --id <id>\n"
        << "  nanshe_windows_extension_host enable --state <dir> --id <id>\n"
        << "  nanshe_windows_extension_host disable --state <dir> --id <id>\n"
        << "  nanshe_windows_extension_host invoke --state <dir> --id <id> -- <args>\n"
        << "  nanshe_windows_extension_host status --state <dir>\n"
        << "  nanshe_windows_extension_host demo --state <dir> --workspace <dir> --fixtures <dir>\n";
}

void print_info(const ExtensionInfo& info) {
    std::cout << "EXT id=" << info.id
              << " name=\"" << info.name << "\""
              << " available=" << (info.available ? "yes" : "no")
              << " enabled=" << (info.enabled ? "yes" : "no")
              << " availability=" << info.availability << "\n";
    std::cout << "DESC " << info.description << "\n";
}

int cmd_demo(const std::wstring& state, const std::wstring& workspace, const std::wstring& fixtures) {
    std::cout << "DEMO begin extension framework workflow\n";
    if (!ensure_dir(state) || !ensure_dir(workspace)) {
        std::cout << "ERROR demo directories refused\n";
        return 1;
    }
    EnableState defaults;
    persist_state(state, defaults);
    const auto listed = list_extensions(state);
    std::cout << "LIST count=" << listed.size() << "\n";
    for (const auto& info : listed) print_info(info);
    if (listed.size() != 2) return 1;

    const std::wstring pdf_workspace = join_path(workspace, L"pdf");
    std::vector<std::wstring> pdf_args = {L"demo", L"--workspace", pdf_workspace, L"--fixtures",
                                          fixtures};
    std::vector<wchar_t*> pdf_argv;
    for (auto& arg : pdf_args) pdf_argv.push_back(arg.data());
    auto pdf = invoke_extension(state, kPdfId, static_cast<int>(pdf_argv.size()), pdf_argv.data());
    std::cout << "INVOKE id=pdf_workspace status=" << pdf.status << "\n";
    if (!pdf.ok) return pdf.exit_code == 0 ? 1 : pdf.exit_code;

    const std::wstring notes_workspace = join_path(workspace, L"notes");
    std::vector<std::wstring> add_args = {L"add", L"--workspace", notes_workspace, L"--text",
                                          L"Willow research note"};
    std::vector<wchar_t*> add_argv;
    for (auto& arg : add_args) add_argv.push_back(arg.data());
    auto added = invoke_extension(state, kNotesId, static_cast<int>(add_argv.size()), add_argv.data());
    std::cout << "INVOKE id=local_notes status=" << added.status << "\n";
    if (!added.ok) return 1;

    auto disabled = set_extension_enabled(state, kNotesId, false);
    std::cout << "DISABLE id=local_notes status=" << disabled.status << "\n";
    if (!disabled.ok) return 1;
    std::vector<std::wstring> list_args = {L"list", L"--workspace", notes_workspace};
    std::vector<wchar_t*> list_argv;
    for (auto& arg : list_args) list_argv.push_back(arg.data());
    auto refused = invoke_extension(state, kNotesId, static_cast<int>(list_argv.size()),
                                    list_argv.data());
    std::cout << "INVOKE id=local_notes status=" << refused.status << " detail=" << refused.detail
              << "\n";
    if (refused.ok || refused.status != "refused") return 1;

    auto enabled = set_extension_enabled(state, kNotesId, true);
    std::cout << "ENABLE id=local_notes status=" << enabled.status << "\n";
    if (!enabled.ok) return 1;
    auto again = invoke_extension(state, kNotesId, static_cast<int>(list_argv.size()),
                                  list_argv.data());
    std::cout << "INVOKE id=local_notes status=" << again.status << "\n";
    if (!again.ok) return 1;

    std::cout << extension_status_text(state);
    std::cout << "DEMO complete two extensions with enable/disable controls\n";
    std::cout << "BOUNDARY inference model not loaded\n";
    return 0;
}

} // namespace

std::vector<ExtensionInfo> list_extensions(const std::wstring& state_dir) {
    EnableState state;
    load_state(state_dir, state);
    return {make_pdf(state), make_notes(state)};
}

bool inspect_extension(const std::wstring& state_dir, const std::string& id, ExtensionInfo& out) {
    for (const auto& info : list_extensions(state_dir)) {
        if (info.id == id) {
            out = info;
            return true;
        }
    }
    return false;
}

ExtensionResult set_extension_enabled(const std::wstring& state_dir, const std::string& id,
                                      bool enabled) {
    ExtensionResult result;
    if (!known_id(id)) {
        result.status = "error";
        result.detail = "unknown extension";
        result.exit_code = 1;
        return result;
    }
    EnableState state;
    if (!load_state(state_dir, state)) {
        result.status = "error";
        result.detail = "extension state unreadable";
        result.exit_code = 1;
        return result;
    }
    if (id == kPdfId) state.pdf_workspace = enabled;
    if (id == kNotesId) state.local_notes = enabled;
    if (!persist_state(state_dir, state)) {
        result.status = "error";
        result.detail = "extension state persist failed";
        result.exit_code = 1;
        return result;
    }
    result.ok = true;
    result.status = "ok";
    result.detail = enabled ? "enabled" : "disabled";
    result.exit_code = 0;
    std::cout << (enabled ? "ENABLE" : "DISABLE") << " id=" << id
              << " enabled=" << (enabled ? "yes" : "no") << "\n";
    return result;
}

ExtensionResult invoke_extension(const std::wstring& state_dir, const std::string& id, int argc,
                                 wchar_t** argv) {
    ExtensionResult result;
    ExtensionInfo info;
    if (!inspect_extension(state_dir, id, info)) {
        result.status = "error";
        result.detail = "unknown extension";
        result.exit_code = 1;
        std::cout << "ERROR invoke unknown extension\n";
        return result;
    }
    if (!info.enabled) {
        result.status = "refused";
        result.detail = "extension disabled";
        result.exit_code = 2;
        std::cout << "REFUSED invoke id=" << id << " disabled\n";
        return result;
    }
    if (!info.available) {
        result.status = "held";
        result.detail = "extension unavailable";
        result.exit_code = 2;
        std::cout << "HELD invoke id=" << id << " unavailable\n";
        return result;
    }
    const int rc = id == kPdfId ? invoke_pdf(argc, argv) : invoke_notes(argc, argv);
    result.ok = rc == 0;
    result.status = rc == 0 ? "ok" : (rc == 2 ? "held" : "error");
    result.detail = result.ok ? "completed" : "extension returned an error";
    result.exit_code = rc;
    return result;
}

std::string extension_status_text(const std::wstring& state_dir) {
    std::ostringstream out;
    out << "nanshe.extensions/1\n";
    for (const auto& info : list_extensions(state_dir)) {
        out << "id=" << info.id
            << " available=" << (info.available ? "yes" : "no")
            << " enabled=" << (info.enabled ? "yes" : "no")
            << " availability=" << info.availability << "\n";
    }
    return out.str();
}

int run_extension_host(int argc, wchar_t** argv) {
    if (argc < 2) {
        print_help();
        return 1;
    }
    const std::wstring cmd = argv[1];
    if (cmd == L"help" || cmd == L"--help") {
        print_help();
        return 0;
    }
    const wchar_t* state = arg_value(argc, argv, L"--state");
    if (cmd == L"demo") {
        const wchar_t* workspace = arg_value(argc, argv, L"--workspace");
        const wchar_t* fixtures = arg_value(argc, argv, L"--fixtures");
        if (!state || !workspace || !fixtures) {
            print_help();
            return 1;
        }
        return cmd_demo(state, workspace, fixtures);
    }
    if (!state) {
        print_help();
        return 1;
    }
    if (cmd == L"list") {
        const auto listed = list_extensions(state);
        std::cout << "LIST count=" << listed.size() << "\n";
        for (const auto& info : listed) print_info(info);
        return 0;
    }
    if (cmd == L"status") {
        const std::string text = extension_status_text(state);
        std::cout << text;
        if (ensure_dir(state)) write_text(join_path(state, L"extensions.status"), text);
        return 0;
    }
    const wchar_t* id_arg = arg_value(argc, argv, L"--id");
    if (!id_arg) {
        print_help();
        return 1;
    }
    const std::string id = wide_to_utf8(id_arg);
    if (cmd == L"inspect") {
        ExtensionInfo info;
        if (!inspect_extension(state, id, info)) {
            std::cout << "ERROR inspect unknown extension\n";
            return 1;
        }
        print_info(info);
        return 0;
    }
    if (cmd == L"enable") return set_extension_enabled(state, id, true).exit_code;
    if (cmd == L"disable") return set_extension_enabled(state, id, false).exit_code;
    if (cmd == L"invoke") {
        int start = 2;
        for (int i = 2; i < argc; ++i) {
            if (std::wstring(argv[i]) == L"--") {
                start = i;
                break;
            }
        }
        const auto result = invoke_extension(state, id, argc - start, argv + start);
        std::cout << "RESULT id=" << id << " status=" << result.status
                  << " detail=" << result.detail << "\n";
        return result.exit_code;
    }
    print_help();
    return 1;
}

} // namespace nanshe::win_research
#endif
