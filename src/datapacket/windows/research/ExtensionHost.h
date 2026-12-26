#pragma once
#ifdef _WIN32
// Trusted built-in extension host. No downloaded plugins, no network listener,
// and no inference-model restart. PDF content remains untrusted data.
#include <string>
#include <vector>

namespace nanshe::win_research {

struct ExtensionInfo {
    std::string id;
    std::string name;
    std::string description;
    bool available = false;
    bool enabled = false;
    std::string availability;
};

struct ExtensionResult {
    bool ok = false;
    std::string status;
    std::string detail;
    int exit_code = 1;
};

std::vector<ExtensionInfo> list_extensions(const std::wstring& state_dir);
bool inspect_extension(const std::wstring& state_dir, const std::string& id, ExtensionInfo& out);
ExtensionResult set_extension_enabled(const std::wstring& state_dir, const std::string& id, bool enabled);
ExtensionResult invoke_extension(const std::wstring& state_dir, const std::string& id, int argc,
                                 wchar_t** argv);
std::string extension_status_text(const std::wstring& state_dir);
int run_extension_host(int argc, wchar_t** argv);

} // namespace nanshe::win_research
#endif
