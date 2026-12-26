# Supply only the missing process primitive in the isolated Linux packet target.
set(api "${root}/src/extensions/ExtensionApi.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${api}")
file(READ "${api}" source)
set(stub [=[bool run_git(const fs::path&, const std::vector<std::string>&, std::string&, std::string& error, bool&, int&) {
    error = "git inspection unavailable";
    return false;
}]=])
string(FIND "${source}" "${stub}" found)
if(found EQUAL -1)
    message(FATAL_ERROR "Reconcile new git_workspace backend before enabling Core GitRead")
endif()
string(REPLACE "${stub}" "#include \"GitRead.inc\"" source "${source}")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/ResidentRegistry.cpp")
file(CONFIGURE OUTPUT "${generated}" CONTENT "#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
namespace interop { bool gitStop(); }
@source@" @ONLY)
target_sources(nanshe-packet PRIVATE "${generated}")
target_include_directories(nanshe-packet PRIVATE "${root}/src/extensions" "${CMAKE_CURRENT_SOURCE_DIR}")
