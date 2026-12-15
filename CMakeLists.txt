cmake_minimum_required(VERSION 3.15)
project(salix_nanshe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Keep warnings local: do not turn third-party llama.cpp warnings into app errors.
add_library(nanshe_core STATIC
    src/core/PromptRequestProcessor.cpp
    src/transport/FrameProtocol.cpp
)
target_include_directories(nanshe_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(nanshe_core PUBLIC cxx_std_17)

if(MSVC)
    target_compile_options(nanshe_core PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# The named-pipe transport is a Windows-only library, not a production daemon.
# Explicit current-user ACL and local-only pipe restrictions are part of the code.
if(WIN32)
    add_library(nanshe_windows_pipe STATIC
        src/platform/windows/WindowsNamedPipeTransport.cpp
    )
    target_link_libraries(nanshe_windows_pipe PUBLIC nanshe_core PRIVATE advapi32)
    target_include_directories(nanshe_windows_pipe PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(nanshe_windows_pipe PUBLIC cxx_std_17)
    if(MSVC)
        target_compile_options(nanshe_windows_pipe PRIVATE /W4 /WX)
    endif()
endif()

if(WIN32)
    # Development-only process lifecycle: explicitly no model or agent execution.
    add_executable(nanshe-dev-server src/platform/windows/NansheDevServerMain.cpp)
    target_link_libraries(nanshe-dev-server PRIVATE nanshe_windows_pipe)
    add_executable(nanshe-win-client src/platform/windows/NansheWinClientMain.cpp)
    target_link_libraries(nanshe-win-client PRIVATE nanshe_windows_pipe)
    if(MSVC)
        target_compile_options(nanshe-dev-server PRIVATE /W4 /WX)
        target_compile_options(nanshe-win-client PRIVATE /W4 /WX)
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

# The current production daemon and CLI are OpenBSD-specific. Windows builds
# intentionally compile the portable core and real CTests, not a fake daemon.
# Runtime support must be enabled after a genuine Windows transport exists.
set(_nanshe_runtime_default OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
    set(_nanshe_runtime_default ON)
endif()
option(NANSHE_BUILD_RUNTIME "Build the existing OpenBSD daemon and CLI" ${_nanshe_runtime_default})

if(NANSHE_BUILD_RUNTIME)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
        message(FATAL_ERROR
            "NANSHE_BUILD_RUNTIME currently supports OpenBSD only. "
            "Windows daemon/transport is not yet implemented; use "
            "-DNANSHE_BUILD_RUNTIME=OFF for portable core and CTests.")
    endif()

    set(LLAMA_BUILD_TESTS OFF)
    set(LLAMA_BUILD_TOOLS OFF)
    set(LLAMA_BUILD_EXAMPLES OFF)
    set(LLAMA_BUILD_SERVER OFF)
    set(LLAMA_BUILD_COMMON OFF)
    set(LLAMA_TOOLS_INSTALL OFF)

    add_subdirectory(vendor/llama-cpp EXCLUDE_FROM_ALL)
    add_subdirectory(src/daemon)
    add_subdirectory(src/client)
endif()

message(STATUS "Nanshe runtime enabled: ${NANSHE_BUILD_RUNTIME}")
message(STATUS "Nanshe CTest enabled: ${BUILD_TESTING}")
