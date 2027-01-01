#ifdef _WIN32
#include "PdfOperator.h"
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
    const std::wstring root = std::wstring(buf) + L"NanshePdfOp_" + std::to_wstring(GetCurrentProcessId()) +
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
    return run_pdf_operator(static_cast<int>(argv.size()), argv.data());
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string name = argv[1];
    if (name == "operator_help") {
        return run_args({L"nanshe_windows_pdf_operator", L"help"}) == 0 ? 0 : 1;
    }
    if (name == "operator_held") {
        SetEnvironmentVariableA("NANSHE_WIN_RESEARCH_PDF_EXTRACT", nullptr);
        const auto root = make_root();
        if (root.empty()) return 1;
        const int rc = run_args({L"nanshe_windows_pdf_operator", L"import", L"--pdf", L"missing.pdf",
                                 L"--workspace", root, L"--approve"});
        remove_tree(root);
        return rc == 2 ? 0 : 1;
    }
    if (name == "real_operator_demo") {
        if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
            std::cout << "HELD real_operator_demo approved PDFium not enabled\n";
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
        const int rc = run_args({L"nanshe_windows_pdf_operator", L"demo", L"--workspace", root,
                                 L"--fixtures", fixtures});
        remove_tree(root);
        return rc == 0 ? 0 : 1;
    }
    return 2;
}
#endif
