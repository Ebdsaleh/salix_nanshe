#ifdef _WIN32
#include "ExtensionHost.h"
#include "PdfiumExtract.h"
#include <windows.h>
#include <iostream>
#include <string>
#include <vector>

using namespace nanshe::win_research;

namespace {

std::wstring make_root() {
    wchar_t buf[1024]{};
    const DWORD n = GetTempPathW(1024, buf);
    if (n == 0 || n >= 1024) return {};
    const std::wstring root = std::wstring(buf) + L"NansheExt_" + std::to_wstring(GetCurrentProcessId()) +
                              L"_" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(root.c_str(), nullptr)) return {};
    return root;
}

void remove_tree(const std::wstring& root) {
    if (root.empty()) return;
    WIN32_FIND_DATAW fd{};
    const std::wstring glob = root + L"\\*";
    HANDLE find = FindFirstFileW(glob.c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            const std::wstring path = root + L"\\" + fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                remove_tree(path);
            } else {
                DeleteFileW(path.c_str());
            }
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    RemoveDirectoryW(root.c_str());
}

int run_args(const std::vector<std::wstring>& args) {
    std::vector<wchar_t*> argv;
    argv.reserve(args.size());
    for (const auto& arg : args) argv.push_back(const_cast<wchar_t*>(arg.c_str()));
    return run_extension_host(static_cast<int>(argv.size()), argv.data());
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string name = argv[1];
    if (name == "ext_help") {
        return run_args({L"nanshe_windows_extension_host", L"help"}) == 0 ? 0 : 1;
    }
    if (name == "ext_list") {
        const auto root = make_root();
        if (root.empty()) return 1;
        const int rc = run_args({L"nanshe_windows_extension_host", L"list", L"--state", root});
        const auto listed = list_extensions(root);
        remove_tree(root);
        return rc == 0 && listed.size() == 2 && listed[0].id == "pdf_workspace" &&
                       listed[1].id == "local_notes"
                   ? 0
                   : 1;
    }
    if (name == "ext_notes_roundtrip") {
        const auto root = make_root();
        if (root.empty()) return 1;
        const std::wstring notes = root + L"\\notes";
        CreateDirectoryW(notes.c_str(), nullptr);
        const int added = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                    L"--id", L"local_notes", L"--", L"add", L"--workspace", notes,
                                    L"--text", L"Willow research note"});
        const int listed = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                     L"--id", L"local_notes", L"--", L"list", L"--workspace", notes});
        const int searched = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                       L"--id", L"local_notes", L"--", L"search", L"--workspace",
                                       notes, L"--query", L"Willow"});
        remove_tree(root);
        return added == 0 && listed == 0 && searched == 0 ? 0 : 1;
    }
    if (name == "ext_disable_refuse") {
        const auto root = make_root();
        if (root.empty()) return 1;
        const std::wstring notes = root + L"\\notes";
        CreateDirectoryW(notes.c_str(), nullptr);
        const int disabled = run_args({L"nanshe_windows_extension_host", L"disable", L"--state", root,
                                       L"--id", L"local_notes"});
        const int refused = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                      L"--id", L"local_notes", L"--", L"list", L"--workspace", notes});
        const int enabled = run_args({L"nanshe_windows_extension_host", L"enable", L"--state", root,
                                      L"--id", L"local_notes"});
        const int again = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                    L"--id", L"local_notes", L"--", L"list", L"--workspace", notes});
        remove_tree(root);
        return disabled == 0 && refused == 2 && enabled == 0 && again == 0 ? 0 : 1;
    }
    if (name == "ext_status") {
        const auto root = make_root();
        if (root.empty()) return 1;
        const int rc = run_args({L"nanshe_windows_extension_host", L"status", L"--state", root});
        const std::string text = extension_status_text(root);
        remove_tree(root);
        return rc == 0 && text.find("nanshe.extensions/1") == 0 &&
                       text.find("id=pdf_workspace") != std::string::npos &&
                       text.find("id=local_notes") != std::string::npos
                   ? 0
                   : 1;
    }
    if (name == "ext_pdf_held") {
        if (pdfium_compiled() && pdfium_runtime_opt_in()) {
            std::cout << "SKIP ext_pdf_held PDFium currently enabled\n";
            return 0;
        }
        const auto root = make_root();
        if (root.empty()) return 1;
        const int rc = run_args({L"nanshe_windows_extension_host", L"invoke", L"--state", root,
                                 L"--id", L"pdf_workspace", L"--", L"help"});
        remove_tree(root);
        return rc == 2 ? 0 : 1;
    }
    if (name == "real_ext_demo") {
        if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
            std::cout << "HELD real_ext_demo approved PDFium not enabled\n";
            return 1;
        }
        const auto root = make_root();
        if (root.empty()) return 1;
        std::wstring fixtures;
        {
            const std::string path = NANSHE_WIN_RESEARCH_FIXTURES;
            fixtures.assign(path.begin(), path.end());
            for (auto& ch : fixtures) {
                if (ch == L'/') ch = L'\\';
            }
        }
        const int rc = run_args({L"nanshe_windows_extension_host", L"demo", L"--state", root,
                                 L"--workspace", root + L"\\work", L"--fixtures", fixtures});
        remove_tree(root);
        return rc == 0 ? 0 : 1;
    }
    return 2;
}
#endif
