// ExtensionApi.cpp references the optional Windows host even in NET-OFF builds.
// No PDF functions or PDFium dependencies are admitted in this configuration.
#include <datapacket/windows/research/ExtensionHost.h>
namespace nanshe::win_research {
std::vector<ExtensionInfo> list_extensions(const std::wstring &) { return {}; }
ExtensionResult invoke_extension(const std::wstring &, const std::string &, int, wchar_t **) {
    return {false, "held", "PDF host not linked", 2};
}
}
