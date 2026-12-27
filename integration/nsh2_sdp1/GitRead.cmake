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
# Wrap only the generated adapter, never edit the shared registry source.
set(signature "ExtensionResponse git_workspace_invoke(const ExtensionRequest& request) {")
string(FIND "${source}" "${signature}" invoke_pos)
if(invoke_pos EQUAL -1)
    message(FATAL_ERROR "Reconcile Core Git snapshot scope")
endif()
set(wrapper [=[ExtensionResponse git_inspect_snapshot(const ExtensionRequest&);
ExtensionResponse git_workspace_invoke(const ExtensionRequest& request) {
    const auto path=request.args.find("path");
    if(path!=request.args.end() && !path->second.empty() && privateGitPath(path->second))
        return files_error(request.id,"git path refused");
    if(gitView) return files_error(request.id,"recursive git inspection");
    GitSnapshot view;
    struct Reset { ~Reset(){gitView=nullptr;} } reset;
    gitView=&view;
    try {
        auto response=git_inspect_snapshot(request);
        if(!view.failed && view.live()) return response;
    } catch(...) {}
    return files_error(request.id,"git inspection failed or refused");
}
ExtensionResponse git_inspect_snapshot(const ExtensionRequest& request) {]=])
string(REPLACE "${signature}" "${wrapper}" source "${source}")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/ResidentRegistry.cpp")
file(CONFIGURE OUTPUT "${generated}" CONTENT "#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
namespace interop { bool gitStop(); }
@source@" @ONLY)
target_sources(nanshe-packet PRIVATE "${generated}")
target_include_directories(nanshe-packet PRIVATE "${root}/src/extensions" "${CMAKE_CURRENT_SOURCE_DIR}")

# Same generated reader as the resident service. The CLI supplies typed fixture requests.
add_executable(packet_git_reader "${generated}" "${root}/src/extensions/ExtensionAdapterMain.cpp" GitTestStop.cpp)
target_include_directories(packet_git_reader PRIVATE "${root}/src" "${root}/src/extensions" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(packet_git_reader PRIVATE cxx_std_17)
add_test(NAME sdp1.git.reader COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/git_reader_test.py" "$<TARGET_FILE:packet_git_reader>")
set_tests_properties(sdp1.git.reader PROPERTIES TIMEOUT 35)
