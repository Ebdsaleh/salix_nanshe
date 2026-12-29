cmake_minimum_required(VERSION 3.15)

# Telemetry (D-B02-5 P4, edition-002): build-time source identity, defined on nanshe-model-pipe
# only. <out_commit> is the exact 40-hex HEAD only when <root> is Git's own top level and the
# checkout, untracked files included, is clean. Otherwise it is "unknown" and <out_reason> is
# one fixed token, never a path: git-missing, git-timeout, git-failed, not-a-repository,
# wrong-root, bad-head or dirty ("clean" on success). Each Git command is bounded to 5 s. This
# is configure-time metadata, not runtime attestation: a later commit needs a fresh configure.
# Root identity uses Git's --show-prefix rather than CMake REALPATH: on Windows, CMake 3.28
# REALPATH and file(REAL_PATH) leave a directory symlink unresolved while Git resolves the
# target, which previously classified a valid root symlink as wrong-root. An empty prefix
# means <root> is the repository top level, including through a directory symlink. A non-empty
# prefix means a subdirectory or a symlink to a subdirectory.
# tests/CMakeLists.txt loads this function in script mode (nanshe.telemetry.source_* controls).
function(nanshe_source_provenance git root out_commit out_reason)
    set(commit "unknown")
    if(NOT git OR NOT EXISTS "${git}")
        set(reason "git-missing")
    else()
        execute_process(COMMAND "${git}" -C "${root}" rev-parse --show-toplevel
            RESULT_VARIABLE rc OUTPUT_VARIABLE top ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 5)
        if(rc MATCHES "timeout")
            set(reason "git-timeout")
        elseif(NOT rc MATCHES "^[0-9]+$")
            set(reason "git-failed")
        elseif(NOT rc EQUAL 0 OR top STREQUAL "")
            set(reason "not-a-repository")
        else()
            execute_process(COMMAND "${git}" -C "${root}" rev-parse --show-prefix
                RESULT_VARIABLE prefix_rc OUTPUT_VARIABLE prefix ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 5)
            if(prefix_rc MATCHES "timeout")
                set(reason "git-timeout")
            elseif(NOT prefix_rc MATCHES "^[0-9]+$")
                set(reason "git-failed")
            elseif(NOT prefix_rc EQUAL 0)
                set(reason "git-failed")
            elseif(NOT prefix STREQUAL "")
                set(reason "wrong-root")
            else()
                execute_process(COMMAND "${git}" -C "${root}" rev-parse --verify --quiet "HEAD^{commit}"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE head ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 5)
                string(LENGTH "${head}" head_length)
                if(rc MATCHES "timeout")
                    set(reason "git-timeout")
                elseif(NOT rc MATCHES "^[0-9]+$")
                    set(reason "git-failed")
                elseif(NOT rc EQUAL 0 OR NOT head MATCHES "^[0-9a-f]+$" OR NOT head_length EQUAL 40)
                    set(reason "bad-head")
                else()
                    execute_process(COMMAND "${git}" -C "${root}" status --porcelain=v1 --untracked-files=all
                        RESULT_VARIABLE rc OUTPUT_VARIABLE status ERROR_QUIET TIMEOUT 5)
                    if(rc MATCHES "timeout")
                        set(reason "git-timeout")
                    elseif(NOT rc EQUAL 0)
                        set(reason "git-failed")
                    elseif(NOT status STREQUAL "")
                        set(reason "dirty")
                    else()
                        set(commit "${head}")
                        set(reason "clean")
                    endif()
                endif()
            endif()
        endif()
    endif()
    set(${out_commit} "${commit}" PARENT_SCOPE)
    set(${out_reason} "${reason}" PARENT_SCOPE)
endfunction()
if(CMAKE_SCRIPT_MODE_FILE)
    return()   # script mode (tests/CMakeLists.txt): load nanshe_source_provenance only
endif()

project(salix_nanshe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Adaptive inference (DOT NANSHE-ADAPTIVE-DOT-DESIGN-M01 _002): typed outcomes, the portable
# generation-turn loop, planner and governor. Portable C++17, no model/OS/network code
# (except the thin host-capability sampler).
add_library(nanshe_adaptive STATIC
    src/core/GenerationOutcome.cpp
    src/core/GenerationTurn.cpp
    src/core/InferencePlanner.cpp
    src/core/ResourceGovernor.cpp)
target_include_directories(nanshe_adaptive PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_adaptive PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(nanshe_adaptive PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_adaptive PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Keep warnings local: do not turn third-party llama.cpp warnings into app errors.
add_library(nanshe_core STATIC
    src/core/PromptRequestProcessor.cpp
    src/core/ConversationHistory.cpp
    src/core/ConversationCheckpoint.cpp
    src/core/ConversationSessions.h
    src/core/InferenceDispatchQueue.cpp
    src/core/InferenceWorker.cpp
    src/transport/FrameProtocol.cpp
)
target_include_directories(nanshe_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_features(nanshe_core PUBLIC cxx_std_17)

# Portable std::mutex, condition_variable and future worker contracts.
find_package(Threads REQUIRED)
target_link_libraries(nanshe_core PUBLIC Threads::Threads nanshe_adaptive)

# Pure formatting contract is vendor-independent and available in both builds.
add_library(nanshe_granite_text_chat STATIC
    src/engine/llama/Granite33TextChat.cpp)
target_include_directories(nanshe_granite_text_chat PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_granite_text_chat PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(nanshe_granite_text_chat PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_granite_text_chat PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(MSVC)
    target_compile_options(nanshe_core PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Portable Salix DataPacket v1. No inference, CUDA, OS, scanner, or
# network implementation dependencies; candidate for later extraction.
add_library(salix_datapacket STATIC
    src/datapacket/Sha256.cpp
    src/datapacket/DataPacket.cpp
    src/datapacket/NetworkPolicy.cpp
    src/datapacket/JsonSyntax.cpp
    src/datapacket/Manifest.cpp
    src/datapacket/Consignment.cpp
    src/datapacket/DnsPinning.cpp
    src/datapacket/ReplayLedger.cpp
    src/datapacket/BoundedFetchDriver.cpp
    src/datapacket/ConnectionAttestation.cpp
    src/datapacket/RedirectPolicy.cpp
    src/datapacket/RedirectingStream.cpp
    src/datapacket/RetrievalPipeline.cpp
    src/datapacket/ReadingConsignment.cpp)
target_include_directories(salix_datapacket PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(salix_datapacket PUBLIC cxx_std_17)
target_link_libraries(salix_datapacket PUBLIC Threads::Threads)
if(MSVC)
    target_compile_options(salix_datapacket PRIVATE /W4 /WX)
else()
    target_compile_options(salix_datapacket PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Nanshe native network adapters (M01): real DNS + TLS hop transports implementing the
# DataPacket IResolver/IHopTransport ports. DataPacket core never links them. POSIX uses
# OpenSSL (built when found); the Windows WinHTTP adapter is opt-in until it has passed an
# owner-native MSVC build (NANSHE_ENABLE_NET=ON).
if(WIN32)
    set(_nanshe_net_default OFF)
else()
    find_package(OpenSSL 3.0 QUIET)
    if(OpenSSL_FOUND)
        set(_nanshe_net_default ON)
    else()
        set(_nanshe_net_default OFF)
    endif()
endif()
option(NANSHE_ENABLE_NET "Build Nanshe native HTTPS adapters and online research" ${_nanshe_net_default})
if(NANSHE_ENABLE_NET)
    add_library(nanshe_net STATIC
        src/net/NetTypes.cpp
        src/net/SecureRandom.cpp
        src/net/SystemResolver.cpp
        src/net/LiveFetcher.cpp)
    target_include_directories(nanshe_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(nanshe_net PUBLIC cxx_std_17)
    target_link_libraries(nanshe_net PUBLIC salix_datapacket Threads::Threads)
    if(WIN32)
        target_sources(nanshe_net PRIVATE src/net/WinHttpHopTransport.cpp)
        target_link_libraries(nanshe_net PUBLIC winhttp ws2_32 bcrypt crypt32)
        target_compile_definitions(nanshe_net PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    else()
        find_package(OpenSSL 3.0 REQUIRED)
        target_sources(nanshe_net PRIVATE src/net/PosixTlsHopTransport.cpp)
        target_link_libraries(nanshe_net PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    endif()
    if(MSVC)
        target_compile_options(nanshe_net PRIVATE /W4 /WX)
    else()
        target_compile_options(nanshe_net PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endif()

# Staged NSH2 v2 response-integrity codec (adaptive checkpoint 06). Not advertised on any
# endpoint; NSH1 v1 (src/transport/FrameProtocol.*) is unchanged.
add_library(nanshe_transport_v2 STATIC src/transport/FrameProtocolV2.cpp)
target_include_directories(nanshe_transport_v2 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_transport_v2 PUBLIC cxx_std_17)
target_link_libraries(nanshe_transport_v2 PUBLIC nanshe_adaptive salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_transport_v2 PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_transport_v2 PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Portable research core (M01): bounded JSON, HTML->text, search providers, grounded
# prompt and the DataPacket reading-lane session. No network, OS, model or NSH1 code.
add_library(nanshe_research STATIC
    src/research/Json.cpp
    src/research/HtmlText.cpp
    src/research/SearchProvider.cpp
    src/research/GroundedPrompt.cpp
    src/research/ResearchSession.cpp
    src/research/ResearchAgent.cpp
    src/research/Investigation.cpp)
target_include_directories(nanshe_research PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_research PUBLIC cxx_std_17)
target_link_libraries(nanshe_research PUBLIC salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_research PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_research PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# BICP first bounded vertical slice (DOT NANSHE-BICP-DOT-DESIGN-M01, owner commission
# NANSHE-BICP-CLI-IMPLEMENT-M01): typed source snapshots, deterministic segmentation and
# survey, RAM-only checked artifacts, parent ledger, recheck and synthesis over the existing
# single InferenceWorker. Portable C++17; no model, OS, network or file I/O.
add_library(nanshe_bicp STATIC
    src/bicp/CxxLex.cpp
    src/bicp/Sources.cpp
    src/bicp/Artifacts.cpp
    src/bicp/Pipeline.cpp
    src/bicp/WorkerStageRunner.cpp)
target_include_directories(nanshe_bicp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_bicp PUBLIC cxx_std_17)
target_link_libraries(nanshe_bicp PUBLIC nanshe_core nanshe_adaptive PRIVATE salix_datapacket nanshe_granite_text_chat)
if(MSVC)
    target_compile_options(nanshe_bicp PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_bicp PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Nanshe side of the offline VCCC research-consignment exchange: VCCC-RCM 1 requests,
# VCCC-RCR 1 report reading, verified SDP1 intake from an operator-named delivery folder,
# idempotent request ledger, NANSHE-RCA 1 acknowledgement and the BICP bridge. Portable,
# read-only; no network, no execution, no VCCC code linked.
add_library(nanshe_consignment STATIC
    src/consignment/Request.cpp
    src/consignment/Report.cpp
    src/consignment/Intake.cpp
    src/consignment/Ack.cpp)
target_include_directories(nanshe_consignment PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_consignment PUBLIC cxx_std_17)
target_link_libraries(nanshe_consignment PUBLIC nanshe_bicp salix_datapacket nanshe_core)
if(MSVC)
    target_compile_options(nanshe_consignment PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_consignment PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Operator-named local sources (root-confined, no links, bounded, read-only), shared by
# nanshe-research and future operator front ends.
add_library(nanshe_operator_sources STATIC src/cli/OperatorSources.cpp)
target_include_directories(nanshe_operator_sources PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_operator_sources PUBLIC cxx_std_17)
target_link_libraries(nanshe_operator_sources PUBLIC nanshe_bicp)
if(MSVC)
    target_compile_options(nanshe_operator_sources PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_operator_sources PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Operator commands shared by console front ends (nanshe-research, Windows chat-tools):
# /add /staged /show /request /consignment over the caller's existing InferenceWorker.
add_library(nanshe_operator_session STATIC src/cli/OperatorSession.cpp)
target_include_directories(nanshe_operator_session PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_operator_session PUBLIC cxx_std_17)
target_link_libraries(nanshe_operator_session PUBLIC nanshe_operator_sources nanshe_consignment nanshe_bicp nanshe_core)
if(MSVC)
    target_compile_options(nanshe_operator_session PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_operator_session PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# Win32 quarantine/AMSI is a separately linked optional implementation.
# This library does NOT install services or enable network downloads.
if(WIN32)
    add_library(salix_datapacket_wininspect STATIC
        src/datapacket/windows/WindowsInspection.cpp)
    target_link_libraries(salix_datapacket_wininspect PUBLIC
        salix_datapacket PRIVATE amsi bcrypt)
    if(MSVC)
        target_compile_options(salix_datapacket_wininspect PRIVATE /W4 /WX)
    endif()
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
    # Explicit operator-allowlisted local text reader, no model or tool broker.
    add_library(nanshe_local_read_core STATIC
        src/platform/windows/NansheLocalReadCore.cpp
        src/platform/windows/NansheRepoSearch.cpp)
    target_include_directories(nanshe_local_read_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(nanshe_local_read_core PUBLIC cxx_std_17)
    add_executable(nanshe-local-read
        src/platform/windows/NansheLocalReadMain.cpp)
    target_link_libraries(nanshe-local-read PRIVATE nanshe_local_read_core)
    add_executable(nanshe-repo-search
        src/platform/windows/NansheRepoSearchMain.cpp)
    target_link_libraries(nanshe-repo-search PRIVATE nanshe_local_read_core)
    if(MSVC)
        target_compile_options(nanshe_local_read_core PRIVATE /W4 /WX)
        target_compile_options(nanshe-local-read PRIVATE /W4 /WX)
        target_compile_options(nanshe-repo-search PRIVATE /W4 /WX)
    endif()
endif()

if(WIN32)
    # Explicit operator-controlled private session save/resume; no autosave.
    add_library(nanshe_checkpoint_store STATIC
        src/platform/windows/NansheCheckpointStore.cpp)
    target_include_directories(nanshe_checkpoint_store PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(nanshe_checkpoint_store PUBLIC nanshe_core)
    target_compile_features(nanshe_checkpoint_store PUBLIC cxx_std_17)
    add_executable(nanshe-checkpoint-store-test
        tests/CheckpointStore.test.cpp)
    target_link_libraries(nanshe-checkpoint-store-test PRIVATE
        nanshe_checkpoint_store)

    if(MSVC)
        target_compile_options(nanshe_checkpoint_store PRIVATE /W4 /WX)
        target_compile_options(nanshe-checkpoint-store-test PRIVATE /W4 /WX)
    endif()
endif()

if(WIN32)
    # Public GitHub HTTPS-only exact-commit read; no model or credentials.
    add_library(nanshe_github_read_core STATIC
        src/platform/windows/NansheGithubRead.cpp)
    target_include_directories(nanshe_github_read_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(nanshe_github_read_core PRIVATE winhttp)
    target_compile_features(nanshe_github_read_core PUBLIC cxx_std_17)
    add_executable(nanshe-github-read
        src/platform/windows/NansheGithubReadMain.cpp)
    target_link_libraries(nanshe-github-read PRIVATE nanshe_github_read_core)
    if(MSVC)
        target_compile_options(nanshe_github_read_core PRIVATE /W4 /WX)
        target_compile_options(nanshe-github-read PRIVATE /W4 /WX)
    endif()
    if(BUILD_TESTING)
        add_test(NAME nanshe.github_read.offline_contract
            COMMAND nanshe-github-read --self-test)
        set_tests_properties(nanshe.github_read.offline_contract
            PROPERTIES TIMEOUT 10)
    endif()
endif()

if(WIN32)
    # Live fixed-host Wikipedia search/fetch; no paid keys or arbitrary URL.
    add_library(nanshe_web_research_core STATIC
        src/platform/windows/NansheWebResearch.cpp)
    target_include_directories(nanshe_web_research_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(nanshe_web_research_core PRIVATE winhttp)
    target_compile_features(nanshe_web_research_core PUBLIC cxx_std_17)
    add_executable(nanshe-web-research
        src/platform/windows/NansheWebResearchMain.cpp)
    target_link_libraries(nanshe-web-research PRIVATE
        nanshe_web_research_core)
    if(MSVC)
        target_compile_options(nanshe_web_research_core PRIVATE /W4 /WX)
        target_compile_options(nanshe-web-research PRIVATE /W4 /WX)
    endif()
    if(BUILD_TESTING)
        add_test(NAME nanshe.web_research.offline_contract
            COMMAND nanshe-web-research --self-test)
        set_tests_properties(nanshe.web_research.offline_contract
            PROPERTIES TIMEOUT 10)
    endif()
endif()

if(WIN32)
    # Development-only process lifecycle: explicitly no model or agent execution.
    add_executable(nanshe-dev-server src/platform/windows/NansheDevServerMain.cpp)
    target_link_libraries(nanshe-dev-server PRIVATE nanshe_windows_pipe)
    add_executable(nanshe-win-client src/platform/windows/NansheWinClientMain.cpp)
    target_link_libraries(nanshe-win-client PRIVATE nanshe_windows_pipe)
    # Real model proof uses the same production NSH1 client with a longer
    # bounded inference wait; no GPU/model dependency in this executable.
    add_executable(nanshe-model-acceptance-client
        src/platform/windows/NansheModelAcceptanceClient.cpp)
    target_link_libraries(nanshe-model-acceptance-client PRIVATE nanshe_windows_pipe)
    if(MSVC)
        target_compile_options(nanshe-dev-server PRIVATE /W4 /WX)
        target_compile_options(nanshe-win-client PRIVATE /W4 /WX)
        target_compile_options(nanshe-model-acceptance-client PRIVATE /W4 /WX)
    endif()
endif()

include(CTest)
# "online_research" extension for nanshe.extensions/1. On Windows the registry links the
# Windows research library, so these targets exist when this tree is built as a
# subdirectory of src/datapacket/windows/research (which defines nanshe_extensions).
if(NANSHE_ENABLE_NET AND (NOT WIN32 OR
        CMAKE_SOURCE_DIR STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}/src/datapacket/windows/research"))
    set(NANSHE_EXT_ONLINE_RESEARCH ON)
    if(NOT WIN32)
        add_library(nanshe_extensions STATIC src/extensions/ExtensionApi.cpp)
        target_include_directories(nanshe_extensions PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_features(nanshe_extensions PUBLIC cxx_std_17)
    endif()
    add_library(nanshe_ext_online_research_core STATIC
        src/extensions/online_research/OnlineResearch.cpp
        src/extensions/online_research/Registration.cpp)
    target_include_directories(nanshe_ext_online_research_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(nanshe_ext_online_research_core PUBLIC cxx_std_17)
    target_link_libraries(nanshe_ext_online_research_core PUBLIC
        nanshe_research nanshe_extensions Threads::Threads)
    add_library(nanshe_ext_online_research_live STATIC
        src/extensions/online_research/LiveRunner.cpp
        src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe_ext_online_research_live PUBLIC nanshe_ext_online_research_core nanshe_net)
    add_executable(nanshe-ext-online-research src/extensions/online_research/OnlineResearchMain.cpp)
    target_link_libraries(nanshe-ext-online-research PRIVATE nanshe_ext_online_research_live)
    foreach(_t nanshe_ext_online_research_core nanshe_ext_online_research_live nanshe-ext-online-research)
        if(MSVC)
            target_compile_options(${_t} PRIVATE /W4 /WX /utf-8)
        else()
            target_compile_options(${_t} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endforeach()
endif()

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

# Portable offload policy is built/tested in BOTH CPU and CUDA configurations.
# No GGUF, GPU, CUDA headers or Windows SDK are needed for these tests.
add_library(nanshe_gpu_policy STATIC src/engine/llama/GpuOffloadPolicy.cpp)
target_include_directories(nanshe_gpu_policy PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(nanshe_gpu_policy PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(nanshe_gpu_policy PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_gpu_policy PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(BUILD_TESTING)
    add_executable(nanshe_gpu_policy_test tests/GpuOffloadPolicy.test.cpp)
    target_link_libraries(nanshe_gpu_policy_test PRIVATE nanshe_gpu_policy)
    foreach(scenario IN ITEMS
        cpu_zero one_layer max_layers leading_zero over_max four_digits
        negative plus empty spaces junk cpu_policy cpu_fallback_reject
        gpu_strict gpu_fallback invalid_negative_policy invalid_oversize_policy)
        add_test(NAME "nanshe.gpu_policy.${scenario}"
            COMMAND nanshe_gpu_policy_test "${scenario}")
    endforeach()
endif()

# Explicitly opt in to the substantial llama.cpp build on Windows.
# CPU (existing) and CUDA (new) are separate build directories and cache policies.
option(NANSHE_ENABLE_LLAMA "Build optional local GGUF probe" OFF)
option(NANSHE_CUDA_BUILD "Explicit CUDA toolkit + SM75 model build" OFF)
if(NANSHE_CUDA_BUILD)
    if(NOT WIN32 OR NOT NANSHE_ENABLE_LLAMA OR NOT GGML_CUDA)
        message(FATAL_ERROR "NANSHE_CUDA_BUILD requires Windows, NANSHE_ENABLE_LLAMA=ON and GGML_CUDA=ON")
    endif()
    if(NOT CMAKE_CUDA_ARCHITECTURES STREQUAL "75")
        message(FATAL_ERROR "Nanshe CUDA ERIDU build requires CMAKE_CUDA_ARCHITECTURES=75")
    endif()
    if(NOT DEFINED CUDAToolkit_ROOT OR NOT EXISTS "${CUDAToolkit_ROOT}/bin/nvcc.exe")
        message(FATAL_ERROR "Explicit valid CUDAToolkit_ROOT/bin/nvcc.exe required")
    endif()
    # The pinned ggml optional CCCL download must stay disabled (offline builds).
    set(GGML_CUDA_CUB_3DOT2 OFF CACHE BOOL "Disable optional external CCCL fetch" FORCE)
endif()

if(NANSHE_BUILD_RUNTIME AND NOT CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
    message(FATAL_ERROR
        "NANSHE_BUILD_RUNTIME currently supports OpenBSD only. "
        "Use NANSHE_ENABLE_LLAMA=ON for the optional Windows model probe.")
endif()

if(NANSHE_BUILD_RUNTIME OR NANSHE_ENABLE_LLAMA)
    # Minimal, pinned source build. Do not inherit third-party fatal warnings.
    set(BUILD_SHARED_LIBS OFF)
    set(LLAMA_BUILD_TESTS OFF)
    set(LLAMA_BUILD_TOOLS OFF)
    set(LLAMA_BUILD_EXAMPLES OFF)
    set(LLAMA_BUILD_SERVER OFF)
    set(LLAMA_BUILD_COMMON OFF)
    set(LLAMA_TOOLS_INSTALL OFF)
    set(LLAMA_OPENSSL OFF)
    set(LLAMA_FATAL_WARNINGS OFF)
    set(GGML_FATAL_WARNINGS OFF)
    add_subdirectory(vendor/llama-cpp EXCLUDE_FROM_ALL)
endif()

if(NANSHE_BUILD_RUNTIME)
    add_subdirectory(src/daemon)
    add_subdirectory(src/client)
endif()

if(NANSHE_ENABLE_LLAMA)
    add_library(nanshe_llama_engine STATIC src/engine/llama/Llama_Engine.cpp)
    target_include_directories(nanshe_llama_engine PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(nanshe_llama_engine PUBLIC cxx_std_17)
    target_link_libraries(nanshe_llama_engine PUBLIC nanshe_core
        PRIVATE llama nanshe_granite_text_chat nanshe_gpu_policy)
    if(NANSHE_CUDA_BUILD)
        target_compile_definitions(nanshe_llama_engine PUBLIC NANSHE_WITH_CUDA=1)
    else()
        target_compile_definitions(nanshe_llama_engine PUBLIC NANSHE_WITH_CUDA=0)
    endif()
    if(MSVC)
        target_compile_options(nanshe_llama_engine PRIVATE /W4 /WX)
    endif()

    if(WIN32)
        # One foreground, CPU-only interactive Granite conversation.
        add_executable(nanshe-model-conversation
            src/platform/windows/NansheModelConversationMain.cpp
            src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe-model-conversation PRIVATE
            nanshe_llama_engine nanshe_core nanshe_local_read_core
            nanshe_github_read_core nanshe_web_research_core
            nanshe_checkpoint_store
            # B02-W: /add /staged /request /consignment via the shared operator session.
            nanshe_operator_session)
        if(NANSHE_ENABLE_NET)
            # M01 opt-in: chat-tools `/web` uses the DataPacket reading lane.
            target_sources(nanshe-model-conversation PRIVATE
                src/cli/TopicLookup.cpp src/cli/LiveReadingPort.cpp)
            target_link_libraries(nanshe-model-conversation PRIVATE nanshe_research nanshe_net)
            target_compile_definitions(nanshe-model-conversation PRIVATE NANSHE_ONLINE_RESEARCH=1)
        endif()
        target_compile_options(nanshe-model-conversation PRIVATE /W4 /WX)
        if(BUILD_TESTING)
            add_test(NAME nanshe.granite_conversation.unavailable_model
                COMMAND nanshe-model-conversation --self-test-no-model)
            set_tests_properties(nanshe.granite_conversation.unavailable_model
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.granite_conversation.replay_parser
                COMMAND nanshe-model-conversation --self-test-replay-parser)
            set_tests_properties(nanshe.granite_conversation.replay_parser
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.granite_conversation.smoke_fixture
                COMMAND nanshe-model-conversation --self-test-smoke-fixture)
            set_tests_properties(nanshe.granite_conversation.smoke_fixture
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.granite_conversation.recall_scoring
                COMMAND nanshe-model-conversation --self-test-recall-scoring)
            set_tests_properties(nanshe.granite_conversation.recall_scoring
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.granite_conversation.grounded_prompt
                COMMAND nanshe-model-conversation --self-test-grounded-prompt)
            set_tests_properties(nanshe.granite_conversation.grounded_prompt
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.granite_conversation.tool_command_parser
                COMMAND nanshe-model-conversation --self-test-tool-commands)
            set_tests_properties(nanshe.granite_conversation.tool_command_parser
                PROPERTIES TIMEOUT 10)
        endif()

        # Supervised, model-backed binary stdin/stdout contract for future VCCC.
        # It inherits parent pipes; no named pipe listener or service is opened.
        add_executable(nanshe-model-stdio
            src/platform/windows/NansheModelStdioMain.cpp
            src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe-model-stdio PRIVATE
            nanshe_llama_engine nanshe_core nanshe_transport_v2)
        target_compile_options(nanshe-model-stdio PRIVATE /W4 /WX)
        if(BUILD_TESTING)
            add_test(NAME nanshe.model_stdio.offline_frame
                COMMAND nanshe-model-stdio --self-test)
            set_tests_properties(nanshe.model_stdio.offline_frame
                PROPERTIES TIMEOUT 10)
        endif()


        # Explicitly launched real-model same-user NSH1 pipe endpoint for
        # VCCC; GUI never owns the model or an inference worker.
        add_executable(nanshe-model-pipe
            src/platform/windows/NansheModelPipeMain.cpp
            src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe-model-pipe PRIVATE
            nanshe_llama_engine nanshe_core nanshe_windows_pipe
            nanshe_local_read_core nanshe_github_read_core
            nanshe_web_research_core nanshe_transport_v2)
        target_compile_options(nanshe-model-pipe PRIVATE /W4 /WX)
        find_package(Git QUIET)
        nanshe_source_provenance("${GIT_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}"
            nanshe_pipe_source_commit nanshe_pipe_source_reason)
        message(STATUS "nanshe-model-pipe source: ${nanshe_pipe_source_commit} (${nanshe_pipe_source_reason})")
        target_compile_definitions(nanshe-model-pipe PRIVATE
            "NANSHE_SOURCE_COMMIT=\"${nanshe_pipe_source_commit}\""
            "NANSHE_SOURCE_REASON=\"${nanshe_pipe_source_reason}\"")
        if(BUILD_TESTING)
            add_test(NAME nanshe.model_pipe.cpu_profile_contract
                COMMAND nanshe-model-pipe --self-test-profile)
            add_test(NAME nanshe.model_pipe.gpu_policy_contract
                COMMAND nanshe-model-pipe --self-test-gpu-policy)
            set_tests_properties(nanshe.model_pipe.gpu_policy_contract
                PROPERTIES TIMEOUT 10)
            set_tests_properties(nanshe.model_pipe.cpu_profile_contract
                PROPERTIES TIMEOUT 10)
            add_test(NAME nanshe.model_pipe.synthetic_worker_contract
                COMMAND nanshe-model-pipe --self-test)
            set_tests_properties(nanshe.model_pipe.synthetic_worker_contract
                PROPERTIES TIMEOUT 15)
            add_test(NAME nanshe.model_pipe.rooted_router_contract
                COMMAND "${CMAKE_COMMAND}"
                  "-DNANSHE_MODEL_PIPE:FILEPATH=$<TARGET_FILE:nanshe-model-pipe>"
                  "-DNANSHE_TEST_ROOT:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                  -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/ModelPipeRouterContract.cmake")
            set_tests_properties(nanshe.model_pipe.rooted_router_contract
                PROPERTIES TIMEOUT 20)

        endif()

        add_executable(nanshe-model-probe
            src/platform/windows/NansheModelProbeMain.cpp)
        # The probe directly includes llama.h for the offline template test;
        # link the pinned llama target explicitly to inherit its PUBLIC includes.
        target_link_libraries(nanshe-model-probe PRIVATE nanshe_llama_engine llama)
        target_compile_options(nanshe-model-probe PRIVATE /W4 /WX)

        # One process creates a real local pipe on a separate thread, then
        # sends one Granite request. Never installed as a Windows service.
        add_executable(nanshe-model-loopback
            src/platform/windows/NansheModelLoopbackMain.cpp)
        target_link_libraries(nanshe-model-loopback PRIVATE
            nanshe_llama_engine nanshe_windows_pipe)
        target_compile_options(nanshe-model-loopback PRIVATE /W4 /WX)
        if(BUILD_TESTING)
            add_test(NAME nanshe.llama.unavailable_model
                COMMAND nanshe-model-probe --self-test-no-model)
            add_test(NAME nanshe.llama.granite_template_conformance
                COMMAND nanshe-model-probe --self-test-granite-template)
            add_test(NAME nanshe.llama.granite_history_template
                COMMAND nanshe-model-probe --self-test-granite-history-template)
            add_test(NAME nanshe.windows_model_loopback.unavailable_model
                COMMAND nanshe-model-loopback --self-test-no-model)
        endif()
    endif()
endif()

# Operator research CLI (M01): local model chat + explicit opt-in online research.
# Reuses GraniteConversationEngine when NANSHE_ENABLE_LLAMA=ON; research-only otherwise.
if(NANSHE_ENABLE_NET)
    add_executable(nanshe-research
        src/cli/NansheResearchMain.cpp
        src/cli/LiveReadingPort.cpp
        src/cli/ResearchTurn.cpp)
    target_link_libraries(nanshe-research PRIVATE nanshe_research nanshe_net nanshe_adaptive nanshe_bicp nanshe_consignment nanshe_operator_sources nanshe_operator_session)
    if(NANSHE_ENABLE_LLAMA)
        target_sources(nanshe-research PRIVATE src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe-research PRIVATE nanshe_llama_engine nanshe_core nanshe_gpu_policy)
        target_compile_definitions(nanshe-research PRIVATE NANSHE_RESEARCH_WITH_MODEL=1)
    else()
        target_compile_definitions(nanshe-research PRIVATE NANSHE_RESEARCH_WITH_MODEL=0)
    endif()
    if(MSVC)
        target_compile_options(nanshe-research PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe-research PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
endif()

# Direct CTest and nested CMake router tests need the configured CUDA runtime DLLs.
# Do not depend on a user-wide PATH or deploy vendor DLL copies into the repo.
if(NANSHE_CUDA_BUILD AND WIN32)
    if(CMAKE_VERSION VERSION_LESS "3.22")
        message(FATAL_ERROR "CUDA CTest runtime isolation requires CMake >= 3.22")
    endif()
    if(NOT EXISTS "${CUDAToolkit_ROOT}/bin/cudart64_12.dll")
        message(FATAL_ERROR "Configured CUDA toolkit bin/cudart64_12.dll missing")
    endif()
    set(_nanshe_cuda_runtime_tests
        nanshe.granite_conversation.unavailable_model
        nanshe.granite_conversation.replay_parser
        nanshe.granite_conversation.smoke_fixture
        nanshe.granite_conversation.recall_scoring
        nanshe.granite_conversation.grounded_prompt
        nanshe.granite_conversation.tool_command_parser
        nanshe.model_stdio.offline_frame
        nanshe.model_pipe.cpu_profile_contract
        nanshe.model_pipe.gpu_policy_contract
        nanshe.model_pipe.synthetic_worker_contract
        nanshe.model_pipe.rooted_router_contract
        nanshe.llama.unavailable_model
        nanshe.llama.granite_template_conformance
        nanshe.llama.granite_history_template
        nanshe.windows_model_loopback.unavailable_model)
    if(BUILD_TESTING)
        set_tests_properties(${_nanshe_cuda_runtime_tests} PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${CUDAToolkit_ROOT}/bin")
    endif()
endif()

message(STATUS "Nanshe runtime enabled: ${NANSHE_BUILD_RUNTIME}")
message(STATUS "Nanshe CTest enabled: ${BUILD_TESTING}")
message(STATUS "Nanshe optional llama.cpp probe: ${NANSHE_ENABLE_LLAMA}")
message(STATUS "Nanshe explicit CUDA model build: ${NANSHE_CUDA_BUILD}")
