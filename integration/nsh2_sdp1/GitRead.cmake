# Bind one Core provider per resident or test executable.
set(api "${root}/src/extensions/ExtensionApi.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${api}")
file(READ "${api}" source)
# The registry belongs to the extensions team. Pin the normalised input and
# replace the legacy transport region in the build copy only, on BOTH platforms.
string(REPLACE "\r\n" "\n" source "${source}")
string(SHA256 identity "${source}")
if(NOT identity STREQUAL "8faed55702084ddffc5136c4f39850408791dca0ca6075ad13ab48c1096a1f36")
    message(FATAL_ERROR "Review changed registry before binding Core Git policy")
endif()
string(FIND "${source}" "std::wstring git_environment(" begin)
string(FIND "${source}" "bool git_text(" end)
if(begin LESS 0 OR end LESS_EQUAL begin)
    message(FATAL_ERROR "Missing Git provider boundary")
endif()
string(SUBSTRING "${source}" 0 ${begin} prefix)
string(SUBSTRING "${source}" ${end} -1 suffix)
set(source "${prefix}#endif\n#include \"GitRead.inc\"\n${suffix}")
string(REPLACE "constexpr DWORD kGitTimeoutMs = 8000;" "" source "${source}")
string(REPLACE "git.available = [] { return true; };" "git.available = interop::git_provider::available;" source "${source}")
# Wrap only the generated adapter, never edit the shared registry source.
# Reserve space inside the original 6144-byte payload for the source and scope.
string(REPLACE "kGitMaxPayload = 6144;" "kGitMaxPayload = 6144 - 192;" source "${source}")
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
    GitInvocation view;
    struct Reset { ~Reset(){gitView=nullptr;} } reset;
    gitView=&view;
    try {
        if(!view.live() || !provider::available() || !(view.session=provider::openSession()))
            return files_error(request.id,"git provider held or unavailable");
        auto response=git_inspect_snapshot(request);
        if(!view.failed && view.live() && attributeGitResult(request,response)) return response;
    } catch(...) {}
    return files_error(request.id,"git inspection failed or refused");
}
ExtensionResponse git_inspect_snapshot(const ExtensionRequest& request) {]=])
string(REPLACE "${signature}" "${wrapper}" source "${source}")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/ResidentRegistry.cpp")
file(CONFIGURE OUTPUT "${generated}" CONTENT "#include \"GitProvider.h\"
@source@" @ONLY)
if(WIN32)
    set(required_provider HELD)
    if(TARGET nanshe_windows_research)
        target_link_libraries(nanshe-packet PRIVATE nanshe_windows_research)
    else()
        target_sources(nanshe-packet PRIVATE PdfHeld.cpp)
    endif()
else()
    set(required_provider CORE_LINUX)
endif()
set(NSH2_GIT_PROVIDER "${required_provider}" CACHE STRING "Approved platform binding")
if(NOT NSH2_GIT_PROVIDER STREQUAL required_provider)
    message(FATAL_ERROR "Unqualified or multiple NSH2 Git providers")
endif()
function(bind_reader target provider)
    get_property(bound TARGET ${target} PROPERTY NSH2_READER_BOUND)
    if(bound)
        message(FATAL_ERROR "Duplicate Git provider for ${target}")
    endif()
    set_property(TARGET ${target} PROPERTY NSH2_READER_BOUND TRUE)
    target_sources(${target} PRIVATE "${generated}" "${provider}")
    target_include_directories(${target} PRIVATE "${root}/src" "${root}/src/extensions" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(${target} PRIVATE cxx_std_17)
endfunction()
if(WIN32)
    bind_reader(nanshe-packet GitHeld.cpp)
else()
    bind_reader(nanshe-packet GitLinux.cpp)
    add_executable(packet_git_reader "${root}/src/extensions/ExtensionAdapterMain.cpp" GitTestStop.cpp)
    bind_reader(packet_git_reader GitLinux.cpp)
    add_test(NAME sdp1.git.reader COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/git_reader_test.py" "$<TARGET_FILE:packet_git_reader>")
    set_tests_properties(sdp1.git.reader PROPERTIES TIMEOUT 35)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(packet_git_contract)
    bind_reader(packet_git_contract GitProviderTests.cpp)
    add_test(NAME sdp1.git.provider COMMAND "${Python3_EXECUTABLE}" -I -c
        "import sys,tempfile,subprocess\nwith tempfile.TemporaryDirectory() as d: subprocess.run([sys.argv[1],d],check=True)"
        "$<TARGET_FILE:packet_git_contract>")
    add_test(NAME sdp1.git.index COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/git_index_test.py" "$<TARGET_FILE:packet_git_reader>")
    set_tests_properties(sdp1.git.index sdp1.git.provider PROPERTIES TIMEOUT 45)
endif()
