#ifdef _WIN32
#include "ExtensionHost.h"

int wmain(int argc, wchar_t** argv) {
    return nanshe::win_research::run_extension_host(argc, argv);
}
#endif
