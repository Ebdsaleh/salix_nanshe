// Explicit operator-only file reader CLI: no model or network access.
#include <platform/windows/NansheLocalReadCore.h>
#include <iostream>
#include <string>
#include <string_view>
int wmain(int argc, wchar_t** argv) {
    // Exercises actual Windows handle-based file evidence before model load.
    if (argc == 5 && std::wstring_view(argv[1]) == L"--test-grounded-evidence") {
        const auto result = nanshe::platform::windows::collect_local_evidence(
            argv[2], argv[3], argv[4]);
        if (result.status != 0) return result.status;
        if (result.source_lines.size() > 700) return 5;
        std::cout << "GROUNDED bytes=" << result.source_lines.size() << '\\n'
                  << result.source_lines;
        return 0;
    }
    const bool find_mode = argc == 5 && std::wstring_view(argv[1]) == L"--find";
    if (!find_mode && argc != 3) {
        std::cerr << "Usage: nanshe-local-read ALLOWED_ROOT RELATIVE_TEXT_FILE\n"
                  << "   or: nanshe-local-read --find ALLOWED_ROOT RELATIVE_TEXT_FILE LITERAL\n"
                  << "Requires an explicitly selected root; strictly read-only.\n";
        return 2;
    }
    const std::wstring query = find_mode ? argv[4] : L"";
    const int status = find_mode
        ? nanshe::platform::windows::print_local_excerpt(
            argv[2], argv[3], &query, std::cout)
        : nanshe::platform::windows::print_local_excerpt(
            argv[1], argv[2], nullptr, std::cout);
    if (status != 0) {
        std::cerr << "[Nanshe READ] Rejected: invalid path, unavailable file, "
                     "outside allowlist, or non-text/oversized content (code="
                  << status << ").\n";
    }
    return status;
}
