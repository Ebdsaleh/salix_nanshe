# Telemetry (D-B02-5 P4) provenance controls, run by CTest as `cmake -P tests/CMakeLists.txt`.
# They call the production nanshe_source_provenance() from the root CMakeLists.txt on scratch Git
# roots that this script creates and owns, never on the real checkout.
if(CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.15)
    include("${NANSHE_ROOT}/CMakeLists.txt")
    find_program(nanshe_test_git git)
    if(NOT nanshe_test_git)
        message(FATAL_ERROR "nanshe.telemetry: git is required by this control")
    endif()
    set(scratch "${NANSHE_PROVENANCE_SCRATCH}")
    file(REMOVE_RECURSE "${scratch}")
    file(MAKE_DIRECTORY "${scratch}")
    get_filename_component(scratch "${scratch}" REALPATH)
    # Never let discovery climb out of the scratch area into an enclosing repository.
    set(ENV{GIT_CEILING_DIRECTORIES} "${scratch}")
    set(ENV{GIT_CONFIG_NOSYSTEM} "1")
    function(scratch_git dir)
        execute_process(COMMAND "${nanshe_test_git}" -C "${dir}" -c user.name=nanshe-test
                -c user.email=nanshe-test@invalid -c commit.gpgsign=false -c init.defaultBranch=main ${ARGN}
            RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30 OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT rc EQUAL 0)
            message(FATAL_ERROR "nanshe.telemetry: scratch git ${ARGN} failed (${rc}): ${err}")
        endif()
        set(git_out "${out}" PARENT_SCOPE)
    endfunction()
    function(expect_source label git dir want_commit want_reason)
        nanshe_source_provenance("${git}" "${dir}" got_commit got_reason)
        if(NOT got_commit STREQUAL want_commit OR NOT got_reason STREQUAL want_reason)
            message(FATAL_ERROR "FAIL ${label}: got ${got_commit} ${got_reason}, want ${want_commit} ${want_reason}")
        endif()
        message(STATUS "PASS ${label}: ${got_commit} ${got_reason}")
    endfunction()
    function(make_repo dir)
        file(MAKE_DIRECTORY "${dir}/sub")
        file(WRITE "${dir}/a.txt" "one\n")
        file(WRITE "${dir}/sub/b.txt" "two\n")
        scratch_git("${dir}" init -q)
        scratch_git("${dir}" add a.txt sub/b.txt)
        scratch_git("${dir}" commit -q -m seed)
        scratch_git("${dir}" rev-parse HEAD)
        set(repo_head "${git_out}" PARENT_SCOPE)
    endfunction()
    if(NANSHE_PROVENANCE_CASE STREQUAL "clean")
        make_repo("${scratch}/repo")
        set(clean_head "${repo_head}")
        expect_source(clean "${nanshe_test_git}" "${scratch}/repo" "${clean_head}" clean)
        file(CREATE_LINK "${scratch}/repo" "${scratch}/link" RESULT link_rc SYMBOLIC)
        if(link_rc EQUAL 0)
            expect_source(clean_via_symlink "${nanshe_test_git}" "${scratch}/link" "${clean_head}" clean)
        else()   # e.g. Windows without symlink rights: this one sub-check is reported, not passed
            message(STATUS "NOT RUN clean_via_symlink: symbolic link unavailable (${link_rc})")
        endif()
        make_repo("${scratch}/other")
        file(WRITE "${scratch}/other/other.txt" "other\n")
        scratch_git("${scratch}/other" add other.txt)
        scratch_git("${scratch}/other" commit -q -m other)
        scratch_git("${scratch}/other" rev-parse HEAD)
        set(other_head "${git_out}")
        if(other_head STREQUAL clean_head)
            message(FATAL_ERROR "nanshe.telemetry: unrelated roots produced the same HEAD")
        endif()
        expect_source(unrelated_root_keeps_own_identity "${nanshe_test_git}" "${scratch}/other" "${other_head}" clean)
        if(link_rc EQUAL 0)
            file(CREATE_LINK "${scratch}/other" "${scratch}/other_link" RESULT other_link_rc SYMBOLIC)
            if(other_link_rc EQUAL 0)
                expect_source(unrelated_root_via_symlink "${nanshe_test_git}" "${scratch}/other_link" "${other_head}" clean)
            else()
                message(STATUS "NOT RUN unrelated_root_via_symlink: symbolic link unavailable (${other_link_rc})")
            endif()
        endif()
        file(WRITE "${scratch}/repo/untracked.txt" "x\n")
        expect_source(untracked_is_dirty "${nanshe_test_git}" "${scratch}/repo" unknown dirty)
        if(link_rc EQUAL 0)
            expect_source(dirty_via_symlink "${nanshe_test_git}" "${scratch}/link" unknown dirty)
        endif()
        file(REMOVE "${scratch}/repo/untracked.txt")
        file(WRITE "${scratch}/repo/a.txt" "changed\n")
        expect_source(modified_is_dirty "${nanshe_test_git}" "${scratch}/repo" unknown dirty)
        scratch_git("${scratch}/repo" checkout -q -- a.txt)
        expect_source(restored_is_clean "${nanshe_test_git}" "${scratch}/repo" "${clean_head}" clean)
        expect_source(unrelated_root_still_clean "${nanshe_test_git}" "${scratch}/other" "${other_head}" clean)
    elseif(NANSHE_PROVENANCE_CASE STREQUAL "unknown")
        file(MAKE_DIRECTORY "${scratch}/plain")
        expect_source(not_a_repository "${nanshe_test_git}" "${scratch}/plain" unknown not-a-repository)
        make_repo("${scratch}/repo")
        expect_source(subdirectory_is_wrong_root "${nanshe_test_git}" "${scratch}/repo/sub" unknown wrong-root)
        file(CREATE_LINK "${scratch}/repo/sub" "${scratch}/sublink" RESULT sublink_rc SYMBOLIC)
        if(sublink_rc EQUAL 0)
            expect_source(subdirectory_symlink_is_wrong_root "${nanshe_test_git}" "${scratch}/sublink" unknown wrong-root)
        else()
            message(STATUS "NOT RUN subdirectory_symlink_is_wrong_root: symbolic link unavailable (${sublink_rc})")
        endif()
        make_repo("${scratch}/other")
        expect_source(unrelated_subdirectory_is_wrong_root "${nanshe_test_git}" "${scratch}/other/sub" unknown wrong-root)
        expect_source(missing_git "${scratch}/no-such-git" "${scratch}/repo" unknown git-missing)
        expect_source(empty_git_path "" "${scratch}/repo" unknown git-missing)
        file(MAKE_DIRECTORY "${scratch}/empty")
        scratch_git("${scratch}/empty" init -q)
        expect_source(no_commit_is_bad_head "${nanshe_test_git}" "${scratch}/empty" unknown bad-head)
        if(CMAKE_HOST_UNIX)
            # A Git that hangs is bounded (5 s) and one that cannot be executed is refused.
            file(WRITE "${scratch}/slow-git" "#!/bin/sh\nsleep 8\n")
            execute_process(COMMAND chmod 700 "${scratch}/slow-git" RESULT_VARIABLE chmod_rc)   # file(CHMOD) needs 3.19
            file(WRITE "${scratch}/not-executable-git" "not a program\n")
            execute_process(COMMAND chmod 600 "${scratch}/not-executable-git" RESULT_VARIABLE chmod_rc2)
            if(NOT chmod_rc EQUAL 0 OR NOT chmod_rc2 EQUAL 0)
                message(FATAL_ERROR "nanshe.telemetry: chmod failed (${chmod_rc} ${chmod_rc2})")
            endif()
            expect_source(hanging_git_is_bounded "${scratch}/slow-git" "${scratch}/repo" unknown git-timeout)
            expect_source(unrunnable_git_failed "${scratch}/not-executable-git" "${scratch}/repo" unknown git-failed)
        else()
            message(STATUS "NOT RUN hanging_git_is_bounded, unrunnable_git_failed: POSIX scripts required")
        endif()
        # A SHA-256 object-format repository has a 64-hex HEAD: not the exact 40-hex identity.
        file(MAKE_DIRECTORY "${scratch}/sha256")
        execute_process(COMMAND "${nanshe_test_git}" -C "${scratch}/sha256" init -q --object-format=sha256
            RESULT_VARIABLE sha256_rc OUTPUT_QUIET ERROR_QUIET TIMEOUT 30)
        if(sha256_rc EQUAL 0)
            file(WRITE "${scratch}/sha256/a.txt" "one\n")
            scratch_git("${scratch}/sha256" add a.txt)
            scratch_git("${scratch}/sha256" commit -q -m seed)
            expect_source(sha256_head_is_bad_head "${nanshe_test_git}" "${scratch}/sha256" unknown bad-head)
        else()
            message(STATUS "NOT RUN sha256_head_is_bad_head: this git cannot create SHA-256 repositories")
        endif()
    else()
        message(FATAL_ERROR "nanshe.telemetry: unknown NANSHE_PROVENANCE_CASE '${NANSHE_PROVENANCE_CASE}'")
    endif()
    return()
endif()

# Tests compile real portable production code; no model, GPU, or socket needed.
add_executable(nanshe_core_contract_test
    PromptRequestProcessor.test.cpp
)
target_link_libraries(nanshe_core_contract_test PRIVATE nanshe_core)

if(MSVC)
    target_compile_options(nanshe_core_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_core_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

foreach(scenario IN ITEMS
    forward
    empty_prompt
    exact_limit
    over_limit
    multibyte_limit
    backend_failure
    zero_limit
    empty_response
)
    add_test(NAME "nanshe.core.${scenario}"
        COMMAND nanshe_core_contract_test "${scenario}")
endforeach()

# SDP1 and DPM1 isolated portable contracts. Neither target contains
# inference, CUDA, Windows APIs or any live network adapter.
add_executable(nanshe_datapacket_codec_test DataPacketCodec.test.cpp)
target_link_libraries(nanshe_datapacket_codec_test PRIVATE salix_datapacket)
add_executable(nanshe_datapacket_pipeline_test DataPacketPipeline.test.cpp)
target_link_libraries(nanshe_datapacket_pipeline_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_datapacket_codec_test PRIVATE /W4 /WX)
    target_compile_options(nanshe_datapacket_pipeline_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_datapacket_codec_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    target_compile_options(nanshe_datapacket_pipeline_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    sha_empty sha_abc sha_million
    packet_roundtrip packet_hash packet_header packet_length packet_flags
    packet_version packet_type packet_trailing packet_reserved packet_mime
    packet_atomic packet_oversize
    manifest_roundtrip manifest_corrupt manifest_trailing manifest_bad_reserved
    manifest_truncated manifest_atomic manifest_duplicate_id manifest_duplicate_url
    manifest_budget manifest_zero manifest_http manifest_overlong
    url_https url_userinfo url_loopback url_private url_ipv6 url_bad_dns url_special_use url_redirect
    state_invalid state_scan_gate state_reject state_path
    report_immutable report_deterministic reputation_reversible)
    add_test(NAME "nanshe.datapacket.codec.${scenario}"
        COMMAND nanshe_datapacket_codec_test "${scenario}")
endforeach()
foreach(scenario IN ITEMS
    admitted roundtrip no_execute no_scan scan_error malware no_operator
    tampered_quarantine lost_quarantine fetch_failure offline_default
    private_ip loopback_ip metadata_ip dns_rebind dns_public_private_mix
    dns_special_use excess_dns_addresses tls_missing unpinned redirect_to_private
    redirect_to_http redirect_tls_missing redirect_peer_mismatch
    redirect_over_limit status_302 status_65535 status_65536 mime_mismatch header_lie oversized
    unsupported_content invalid_json valid_json cancelled
    unscanned_cannot_deliver)
    add_test(NAME "nanshe.datapacket.pipeline.${scenario}"
        COMMAND nanshe_datapacket_pipeline_test "${scenario}")
endforeach()

# Actual Win32 quarantine file and AMSI adapter API smoke (no network).
if(WIN32)
    add_executable(nanshe_datapacket_win_test DataPacketWindows.test.cpp)
    target_link_libraries(nanshe_datapacket_win_test PRIVATE salix_datapacket_wininspect)
    if(MSVC)
        target_compile_options(nanshe_datapacket_win_test PRIVATE /W4 /WX)
    endif()
    add_test(NAME nanshe.datapacket.windows_quarantine
        COMMAND nanshe_datapacket_win_test)
    set_tests_properties(nanshe.datapacket.windows_quarantine PROPERTIES TIMEOUT 15)
endif()

# Pure framing contracts: independent of Windows, sockets and the model.
add_executable(nanshe_frame_contract_test FrameProtocol.test.cpp)
target_link_libraries(nanshe_frame_contract_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_frame_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_frame_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    round_trip
    wire_layout
    unknown_type
    oversized_request
    oversized_reply
    boundary_request
    boundary_reply
    version_mismatch
    magic_mismatch
    type_mismatch
    zero_length
    output_unchanged_on_error
)
    add_test(NAME "nanshe.frame.${scenario}"
        COMMAND nanshe_frame_contract_test "${scenario}")
endforeach()

if(WIN32)
    add_executable(nanshe_windows_pipe_test WindowsNamedPipeTransport.test.cpp)
    target_link_libraries(nanshe_windows_pipe_test PRIVATE nanshe_windows_pipe)
    if(MSVC)
        target_compile_options(nanshe_windows_pipe_test PRIVATE /W4 /WX)
    endif()
    foreach(scenario IN ITEMS
        forward
        exact_limit
        empty_prompt
        backend_failure
        response_too_large
        reject_remote_name
        oversize_client
        two_requests
        invalid_timeout
        slow_response_custom
        short_response_timeout
    )
        add_test(NAME "nanshe.windows_pipe.${scenario}"
            COMMAND nanshe_windows_pipe_test "${scenario}")
    endforeach()
endif()

# Each smoke test launches two ACTUAL Windows executables in separate processes.
# Server --once and client --prompt are bounded, non-AI development modes.
if(WIN32)
    add_executable(nanshe_windows_process_test WindowsDevProcess.test.cpp)
    add_dependencies(nanshe_windows_process_test nanshe-dev-server nanshe-win-client)
    if(MSVC)
        target_compile_options(nanshe_windows_process_test PRIVATE /W4 /WX)
    endif()
    foreach(scenario IN ITEMS echo empty unicode)
        add_test(NAME "nanshe.windows_process.${scenario}"
            COMMAND nanshe_windows_process_test
                "$<TARGET_FILE:nanshe-dev-server>"
                "$<TARGET_FILE:nanshe-win-client>"
                "${scenario}")
        set_tests_properties("nanshe.windows_process.${scenario}"
            PROPERTIES TIMEOUT 30)
    endforeach()
endif()

# Source-independent Granite 3.3 restricted text-chat contract.
add_executable(nanshe_granite_format_test Granite33TextChat.test.cpp)
target_link_libraries(nanshe_granite_format_test PRIVATE nanshe_granite_text_chat)
if(MSVC)
    target_compile_options(nanshe_granite_format_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_granite_format_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    simple
    multiline
    utf8
    user_empty
    user_oversize
    user_boundary
    control_injection
    system_injection
    wrong_model
    template_guard
    system_context_scope
    history_two_turns
    history_bad_order
    history_control_injection
    history_oversize
    history_utf8
    angle_brackets_code
    history_angle_brackets
    token_prefix_guard
    inference_prompt_history_limit
    inference_prompt_raw_limit
)
    add_test(NAME "nanshe.granite_format.${scenario}"
        COMMAND nanshe_granite_format_test "${scenario}")
endforeach()

# Portable bounded conversation history contracts. No GGUF or OS listener.
add_executable(nanshe_history_contract_test ConversationHistory.test.cpp)
target_link_libraries(nanshe_history_contract_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_history_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_history_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    first_pair
    three_turns
    pending_reject
    assistant_without_user
    discard_pending
    pair_eviction
    byte_eviction
    failure_atomic
    utf8_valid
    utf8_invalid
    reset_isolation
    bad_limits
)
    add_test(NAME "nanshe.history.${scenario}"
        COMMAND nanshe_history_contract_test "${scenario}")
endforeach()

# Portable inference-admission queue; never instantiates llama.cpp or a listener.
add_executable(nanshe_dispatch_contract_test InferenceDispatchQueue.test.cpp)
target_link_libraries(nanshe_dispatch_contract_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_dispatch_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_dispatch_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    one_job
    fifo
    capacity
    timeout
    invalid_prompt
    stop_drain
    stop_discard
    stop_escalate
    cancel_pending
    single_inflight
    wrong_completion
    wake_on_submit
    wake_on_stop
    inflight_survives_stop
    wait_idle
    concurrent_submit
    invalid_limits
)
    add_test(NAME "nanshe.dispatch.${scenario}"
        COMMAND nanshe_dispatch_contract_test "${scenario}")
    set_tests_properties("nanshe.dispatch.${scenario}" PROPERTIES TIMEOUT 10)
endforeach()

# One uniquely owned model-free IEngine, single worker thread, bounded queue.
# Shutdown is safe for engine lifetime but cannot interrupt active model decode.
add_executable(nanshe_worker_contract_test InferenceWorker.test.cpp)
target_link_libraries(nanshe_worker_contract_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_worker_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_worker_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    null_engine
    one_job
    fifo
    backend_failure
    typed_failure_sanitized
    invalid_prompt
    full_pending
    cancel_queued
    stop_discard
    stop_drain
    lifetime
    stop_empty
    inflight_finish_before_engine_destroy
    failed_then_next
    future_outlives_worker
    queued_cancel_on_destruct
    invalid_limits
)
    add_test(NAME "nanshe.worker.${scenario}"
        COMMAND nanshe_worker_contract_test "${scenario}")
    set_tests_properties("nanshe.worker.${scenario}" PROPERTIES TIMEOUT 10)
endforeach()

# Pure CMake ZIP/manifest/legacy organization contracts, no GGUF or network.
add_test(NAME nanshe.evidence.archive_contract
    COMMAND "${CMAKE_COMMAND}"
        "-DNANSHE_SOURCE_DIR:PATH=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_SOURCE_DIR}/tests/EvidenceArchiveContract.cmake")
set_tests_properties(nanshe.evidence.archive_contract PROPERTIES TIMEOUT 30)

# Bounded per-session history isolation; no listener or model required.
add_executable(nanshe_sessions_contract_test ConversationSessions.test.cpp)
target_link_libraries(nanshe_sessions_contract_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_sessions_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_sessions_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    create isolation pending capacity close_stale id_nonreuse reclaim
    eviction reset unknown_atomic invalid_limits invalid_utf8
)
    add_test(NAME "nanshe.sessions.${scenario}"
        COMMAND nanshe_sessions_contract_test "${scenario}")
endforeach()

# Actual Windows HANDLE-constrained read-only file boundary fixture.
if(WIN32)
    add_test(NAME nanshe.local_read.contract
        COMMAND "${CMAKE_COMMAND}"
            "-DNANSHE_READER:FILEPATH=$<TARGET_FILE:nanshe-local-read>"
            "-DNANSHE_TEST_ROOT:PATH=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/LocalReadContract.cmake")
    set_tests_properties(nanshe.local_read.contract PROPERTIES TIMEOUT 20)
endif()

# Bounded actual filesystem repository scan: real Windows HANDLE reader.
if(WIN32)
    add_test(NAME nanshe.repo_search.contract
        COMMAND "${CMAKE_COMMAND}"
          "-DNANSHE_REPO_SEARCH:FILEPATH=$<TARGET_FILE:nanshe-repo-search>"
          "-DNANSHE_TEST_ROOT:PATH=${CMAKE_CURRENT_BINARY_DIR}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/RepoSearchContract.cmake")
    set_tests_properties(nanshe.repo_search.contract PROPERTIES TIMEOUT 35)
endif()

# Portable bounded checkpoint framing (NO IO, model, network or secrets).
add_executable(nanshe_checkpoint_test ConversationCheckpoint.test.cpp)
target_link_libraries(nanshe_checkpoint_test PRIVATE nanshe_core)
if(MSVC)
    target_compile_options(nanshe_checkpoint_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_checkpoint_test PRIVATE
        -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS roundtrip tampered truncated wrong_magic limits atomic empty)
    add_test(NAME "nanshe.checkpoint.${scenario}"
        COMMAND nanshe_checkpoint_test "${scenario}")
endforeach()

# Actual Windows file API contract with isolated synthetic test directories.
if(WIN32)
    add_test(NAME nanshe.checkpoint.windows_storage
        COMMAND "${CMAKE_COMMAND}"
            "-DNANSHE_CHECKPOINT_EXE:FILEPATH=$<TARGET_FILE:nanshe-checkpoint-store-test>"
            "-DNANSHE_TEST_ROOT:PATH=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/CheckpointStoreContract.cmake")
    set_tests_properties(nanshe.checkpoint.windows_storage PROPERTIES TIMEOUT 25)
endif()

# New private model-profile batch dispatch and immutable evidence contract.
# No GGUF, CUDA toolkit or network connection required.
add_test(NAME nanshe.model_profiles.cmd_contract
    COMMAND "${CMAKE_COMMAND}"
        "-DNANSHE_SOURCE_DIR:PATH=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/ModelProfileRunnerContract.cmake")
set_tests_properties(nanshe.model_profiles.cmd_contract PROPERTIES TIMEOUT 10)

# Source-contract regression for batch labels and isolated CUDA/CPU outputs.
add_test(NAME nanshe.cuda.runner_contract
    COMMAND "${CMAKE_COMMAND}"
        "-DNANSHE_SOURCE_DIR:PATH=${CMAKE_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/CudaRunnerContract.cmake")
set_tests_properties(nanshe.cuda.runner_contract PROPERTIES TIMEOUT 10)

# CMake fail-closed negative tests: do not compile CUDA or load a GGUF.
add_test(NAME nanshe.cuda.configure_rejection_contract
    COMMAND "${CMAKE_COMMAND}"
        "-DNANSHE_SOURCE_DIR:PATH=${CMAKE_SOURCE_DIR}"
        "-DNANSHE_TEST_ROOT:PATH=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/CudaConfigureContract.cmake")
set_tests_properties(nanshe.cuda.configure_rejection_contract PROPERTIES TIMEOUT 60)

# Model-free real process kill/partial-output fixture; no GGUF or network.
# Only register if the system Python launcher exists (ERIDU provides py -3).
if(WIN32)
    find_program(NANSHE_PYTHON_LAUNCHER NAMES py)
    if(NANSHE_PYTHON_LAUNCHER)
        add_test(NAME nanshe.chat_tools.partial_stdout_watchdog
            COMMAND "${NANSHE_PYTHON_LAUNCHER}" -3
                "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_chat_tools_probe.py"
                --self-test-watchdog)
        set_tests_properties(nanshe.chat_tools.partial_stdout_watchdog
            PROPERTIES TIMEOUT 15)
        # Private settings tests create only disposable synthetic GGUF
        # metadata and never read an actual owner's model or VCCC settings.
        add_test(NAME nanshe.model_profiles.private_config_contract
            COMMAND "${NANSHE_PYTHON_LAUNCHER}" -3
                "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_model_profiles_tests.py")
        set_tests_properties(nanshe.model_profiles.private_config_contract
            PROPERTIES TIMEOUT 30)
        # Real GPU inference belongs to the operator acceptance packet, not CTest.
        # These deterministic fixtures test only private config and log parsing.
        add_test(NAME nanshe.cuda.private_config_contract
            COMMAND "${NANSHE_PYTHON_LAUNCHER}" -3
                "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_cuda_root.py"
                --self-test)
        add_test(NAME nanshe.cuda.smoke_parser_contract
            COMMAND "${NANSHE_PYTHON_LAUNCHER}" -3
                "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_cuda_smoke.py"
                --self-test)
        set_tests_properties(nanshe.cuda.private_config_contract
            nanshe.cuda.smoke_parser_contract PROPERTIES TIMEOUT 20)
    endif()
endif()

# NANSHE-ERIDU-C4996-R01: MSVC /W4 /WX rejects CRT functions it deprecates (C4996 -> C2220),
# which GCC/Clang accept silently. Source-level gate on every platform, plus a detector check.
add_test(NAME nanshe.portability.no_msvc_deprecated_crt
    COMMAND ${CMAKE_COMMAND} -DNANSHE_SOURCE_ROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/NoMsvcDeprecatedCrt.cmake)
add_test(NAME nanshe.portability.no_msvc_deprecated_crt_detector
    COMMAND ${CMAKE_COMMAND} -DNANSHE_SELF_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/crt_gate_self_test -P ${CMAKE_CURRENT_SOURCE_DIR}/NoMsvcDeprecatedCrt.cmake)
set_tests_properties(nanshe.portability.no_msvc_deprecated_crt nanshe.portability.no_msvc_deprecated_crt_detector
    PROPERTIES TIMEOUT 60 LABELS "portability")

# Native acceptance helpers (B02-W pin gate): exact-SHA/clean-tree check and read-only
# fixture byte diagnosis on disposable git repositories, and the operator probe's checker.
# Portable: py -3 on Windows, python3 elsewhere. No model, network or owner checkout touched.
if(WIN32 AND NANSHE_PYTHON_LAUNCHER)
    set(_nanshe_py "${NANSHE_PYTHON_LAUNCHER}" -3)
else()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(_nanshe_py "${Python3_EXECUTABLE}")
    endif()
endif()
if(_nanshe_py)
    add_test(NAME nanshe.acceptance.source_pin_contract
        COMMAND ${_nanshe_py} "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_source_pin.py" --self-test)
    add_test(NAME nanshe.acceptance.operator_probe_checker
        COMMAND ${_nanshe_py} "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/windows/nanshe_operator_probe.py" --self-test)
    set_tests_properties(nanshe.acceptance.source_pin_contract nanshe.acceptance.operator_probe_checker
        PROPERTIES TIMEOUT 60 LABELS "acceptance")
endif()

# Portable monotonic transfer-budget gate: all synthetic, zero sockets/model/IO.
add_executable(nanshe_restricted_fetch_budget_test RestrictedFetchBudget.test.cpp)
target_link_libraries(nanshe_restricted_fetch_budget_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_restricted_fetch_budget_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_restricted_fetch_budget_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    happy invalid_zero invalid_large invalid_limits invalid_timeout invalid_redirect_limit
    before_connect connect_timeout total_timeout clock_backwards chunk_over_declared chunk_overflow
    zero_chunk empty_finish cancelled redirect_limit redirect_unconnected redirect_with_body
    redirect_connect_timeout sticky_failure duplicate_begin post_finish configured_cap zero_redirects)
    add_test(NAME "nanshe.datapacket.fetch_budget.${scenario}"
        COMMAND nanshe_restricted_fetch_budget_test "${scenario}")
    set_tests_properties("nanshe.datapacket.fetch_budget.${scenario}"
        PROPERTIES TIMEOUT 10)
endforeach()

# Checkpoints 3-4: model-free transport-binding harness and contract registry
# (no sockets/DNS/TLS/IO). The registry in TransportBinding.test.cpp is the single
# source of truth: Closed contracts are enforced, Open ones (none currently) are
# tripwires, Deferred ones have no scenario and are listed by the status report.
# expect=<status> makes the binary fail (exit 4) if this file and the registry drift.
add_executable(nanshe_transport_binding_test TransportBinding.test.cpp)
target_link_libraries(nanshe_transport_binding_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_transport_binding_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_transport_binding_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    honest_baseline honest_two_hop_redirect_admitted honest_connected_outside_dns_set
    honest_cert_hostname_mismatch honest_untrusted_chain honest_redirect_rebinds_private
    honest_stream_overrun_rejected honest_cancel_mid_stream_stops_transport
    pipeline_cancel_mid_stream budget_stream_ceiling budget_cancel_mid_stream
    budget_slow_trickle_total_timeout)
    add_test(NAME "nanshe.datapacket.transport_binding.guard.${scenario}"
        COMMAND nanshe_transport_binding_test "${scenario}")
    set_tests_properties("nanshe.datapacket.transport_binding.guard.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;transport_binding;guard")
endforeach()
# Contract classification (CP6): PASS / FAIL / XFAIL / XPASS / DEFERRED.
#  closed   -> enforced: exit 0 = PASS, exit 1 = FAIL
#  open     -> known failing: exit 77 = XFAIL (CTest Skipped, never a pass); exit 3 = XPASS
#              (CTest failure that forces human review before promotion)
#  deferred -> not run: exit 77 (CTest Skipped), listed by contract_report
# Skipped therefore means "unresolved requirement", not "passed". The machine-readable
# report (contract_report.json in the build tree) separates XFAIL from DEFERRED.
foreach(scenario IN ITEMS
    forged_peer_pin_dialed_ip_mismatch forged_tls_hostname_mismatch
    forged_tls_untrusted_chain forged_redirect_dns_rebind
    redirect_loop_revisits_url stream_overrun_truncated_as_complete
    stream_overrun_attested_incomplete
    stream_ceiling_enforced_before_buffering cancel_stops_reads_after_signal
    dns_validate_then_dial_validated_ip fetcher_interface_carries_manifest_context
    per_hop_redirect_revalidation_in_transport adapter_boundary_limits_and_observation_contract)
    add_test(NAME "nanshe.datapacket.transport_binding.contract_closed.${scenario}"
        COMMAND nanshe_transport_binding_test "${scenario}" expect=closed)
    set_tests_properties("nanshe.datapacket.transport_binding.contract_closed.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;transport_binding;contract;closed")
endforeach()
set(NANSHE_TRANSPORT_OPEN_CONTRACTS "") # add ids here only with a matching Open registry row
foreach(scenario IN LISTS NANSHE_TRANSPORT_OPEN_CONTRACTS)
    add_test(NAME "nanshe.datapacket.transport_binding.contract_xfail.${scenario}"
        COMMAND nanshe_transport_binding_test "${scenario}" expect=open)
    set_tests_properties("nanshe.datapacket.transport_binding.contract_xfail.${scenario}"
        PROPERTIES TIMEOUT 10 SKIP_RETURN_CODE 77 LABELS "datapacket;transport_binding;contract;xfail")
endforeach()
foreach(scenario IN ITEMS
    socket_derived_observations signer_isolation_and_asymmetric_scheme)
    add_test(NAME "nanshe.datapacket.transport_binding.contract_deferred.${scenario}"
        COMMAND nanshe_transport_binding_test "${scenario}" expect=deferred)
    set_tests_properties("nanshe.datapacket.transport_binding.contract_deferred.${scenario}"
        PROPERTIES TIMEOUT 10 SKIP_RETURN_CODE 77 LABELS "datapacket;transport_binding;contract;deferred")
endforeach()
add_test(NAME nanshe.datapacket.transport_binding.contract_classification_selftest
    COMMAND nanshe_transport_binding_test --selftest)
set_tests_properties(nanshe.datapacket.transport_binding.contract_classification_selftest
    PROPERTIES TIMEOUT 10 LABELS "datapacket;transport_binding;contract;selftest")
# Runs every row and writes the machine-readable report. Counts double as drift
# detection: a registry row not registered above (or a changed class) changes them.
add_test(NAME nanshe.datapacket.transport_binding.contract_report
    COMMAND nanshe_transport_binding_test --report "${CMAKE_CURRENT_BINARY_DIR}/contract_report.json")
set_tests_properties(nanshe.datapacket.transport_binding.contract_report
    PROPERTIES TIMEOUT 20 LABELS "datapacket;transport_binding;contract_report"
    PASS_REGULAR_EXPRESSION "CONTRACT_COUNTS pass=13 fail=0 xfail=0 xpass=0 deferred=2")
# Always-visible plain listing (ctest -V -R contract_status_report). Reports; does not gate.
add_test(NAME nanshe.datapacket.transport_binding.contract_status_report
    COMMAND nanshe_transport_binding_test --status)
set_tests_properties(nanshe.datapacket.transport_binding.contract_status_report
    PROPERTIES TIMEOUT 10 LABELS "datapacket;transport_binding;status_report"
    PASS_REGULAR_EXPRESSION "CONTRACT_SUMMARY closed=13 open=0 deferred=2")

# Checkpoint 4: attestation primitives and pipeline trust-boundary tests.
add_executable(nanshe_connection_attestation_test ConnectionAttestation.test.cpp)
target_link_libraries(nanshe_connection_attestation_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_connection_attestation_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_connection_attestation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    hmac_rfc4231_case1 hmac_rfc4231_case2 hmac_rfc4231_long_key
    isolation_types_unrelated isolation_verifier_has_no_issue isolation_no_downcast_from_verifier
    isolation_signer_cannot_verify roundtrip short_key_fails_closed default_verifier_rejects wrong_key_rejected
    tamper_connected_ip tamper_dialed_ip tamper_tls_chain tamper_tls_hostname
    tamper_complete tamper_status tamper_nonce tamper_issued_at tamper_hop_resolved_at tamper_hop_dialed_at tamper_hop_redirect_status tamper_hop_location tamper_content_hash tamper_content_size
    tamper_item_id tamper_manifest_id tamper_hop_url tamper_resolved_ips tamper_mime
    tamper_tag tamper_extra_hop issue_limits nonce_unique body_deterministic
    pipeline_authentic_admitted pipeline_missing_attestation pipeline_legacy_claims_ignored
    pipeline_legacy_claims_not_needed pipeline_forged_tag pipeline_wrong_key
    pipeline_swapped_bytes pipeline_wrong_item pipeline_wrong_manifest
    pipeline_wrong_correlation pipeline_replay_nonce pipeline_tls_chain_false
    pipeline_tls_hostname_false pipeline_dialed_not_in_answers pipeline_connected_ne_dialed
    pipeline_private_peer pipeline_incomplete pipeline_status_302 pipeline_hop0_url_mismatch
    pipeline_redirect_loop pipeline_too_many_hops pipeline_invalid_verifier
    pipeline_default_verifier_rejects pipeline_replay_across_pipelines pipeline_expired_attestation
    pipeline_future_timestamp pipeline_ledger_full_refused pipeline_invalid_ledger_refused
    pipeline_clock_regression_refused pipeline_policy_failure_does_not_consume_nonce)
    add_test(NAME "nanshe.datapacket.attestation.${scenario}"
        COMMAND nanshe_connection_attestation_test "${scenario}")
    set_tests_properties("nanshe.datapacket.attestation.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;attestation")
endforeach()

# Checkpoint 5 Phase A2: bounded replay ledger.
add_executable(nanshe_replay_ledger_test ReplayLedger.test.cpp)
target_link_libraries(nanshe_replay_ledger_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_replay_ledger_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_replay_ledger_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    accepts_then_rejects_duplicate distinct_nonces_accepted zero_nonce_rejected
    expiry_boundary_inclusive expired_attestation_rejected replay_rejected_within_whole_lifetime
    future_timestamp_rejected clock_regression_fails_closed_without_mutation
    capacity_exhaustion_fails_closed no_eviction_within_lifetime recovery_after_expiry
    memory_bound_holds_under_flood invalid_configuration_rejects_everything
    concurrent_same_nonce_accepted_once concurrent_capacity_exact steady_clock_is_monotonic)
    add_test(NAME "nanshe.datapacket.replay.${scenario}"
        COMMAND nanshe_replay_ledger_test "${scenario}")
    set_tests_properties("nanshe.datapacket.replay.${scenario}"
        PROPERTIES TIMEOUT 20 LABELS "datapacket;replay")
endforeach()

# Checkpoint 5 Phase B: BoundedFetchDriver (scripted streams only; no sockets).
add_executable(nanshe_bounded_fetch_driver_test BoundedFetchDriver.test.cpp)
target_link_libraries(nanshe_bounded_fetch_driver_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_bounded_fetch_driver_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_bounded_fetch_driver_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    happy_path_admitted_by_real_pipeline exact_cap_ok cap_plus_one_oversized
    oversized_never_buffered declared_length_over_cap declared_length_short
    declared_length_long empty_body_incomplete mid_stream_failure
    connect_failure default_stream_fails_closed connect_timeout total_timeout_mid_stream
    clock_regression_before_read clock_regression_during_read cancel_before_connect
    cancel_before_first_read cancel_mid_stream_no_further_reads cancel_at_end_of_stream
    read_overrun_rejected zero_length_data_rejected close_called_once_every_path
    invalid_limits_rejected invalid_item_rejected invalid_signer_rejected
    too_many_hops_rejected attestation_binds_content driver_sets_ids_and_complete
    partial_transfer_leaves_no_evidence replayed_driver_output_refused
    pipeline_supplies_request_context wrong_request_ids_refused_by_pipeline)
    add_test(NAME "nanshe.datapacket.bounded_fetch.${scenario}"
        COMMAND nanshe_bounded_fetch_driver_test "${scenario}")
    set_tests_properties("nanshe.datapacket.bounded_fetch.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;bounded_fetch")
endforeach()

# Checkpoint 6: offline DNS resolution and IP pinning (scripted resolvers/transports only).
add_executable(nanshe_dns_pinning_test DnsPinning.test.cpp)
target_link_libraries(nanshe_dns_pinning_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_dns_pinning_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_dns_pinning_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    pin_selects_first_answer pin_single_answer pin_mixed_public_private_rejected
    pin_private_ranges_rejected pin_ipv6_and_malformed_rejected pin_empty_answer_rejected
    pin_too_many_answers pin_duplicate_answers_rejected pin_default_resolver_fails_closed
    pin_not_found_and_failure pin_invalid_url_never_resolves pin_invalid_policy
    pin_clock_regression revalidate_unchanged revalidate_rebind_to_private
    revalidate_changed_public_requires_repin revalidate_reordered_or_extended_is_changed revalidate_resolver_failure_and_invalid_pin
    fresh_boundary_and_stale fresh_policy_stricter_than_maximum fresh_clock_regression_and_invalid_pin
    fresh_at_is_pure_and_judges_the_supplied_timestamp
    peer_must_equal_pin validate_answers_is_pure_policy pipeline_pinned_admitted
    pipeline_dialed_not_first_answer pipeline_first_of_many_admitted pipeline_mixed_answers_refused
    pipeline_duplicate_answers_refused pipeline_too_many_answers_refused pipeline_peer_differs_from_pin_refused
    pipeline_peer_private_refused pipeline_resolution_age_boundary pipeline_stale_resolution_refused
    pipeline_dialed_before_resolved_refused pipeline_dialed_after_issue_refused pipeline_missing_timestamps_refused
    pipeline_dial_long_before_issue_refused pipeline_redirect_fresh_resolution_admitted pipeline_redirect_reuses_resolution_refused
    pipeline_redirect_rebind_to_private_refused e2e_pinned_transport_admitted e2e_rebinding_resolver_cannot_redirect_dial
    e2e_naive_reresolve_refused e2e_peer_mismatch_stops_transport e2e_naive_peer_mismatch_refused
    e2e_stale_pin_stops_transport e2e_default_resolver_fails_closed e2e_each_redirect_hop_resolves_again
    e2e_reused_resolution_across_hops_refused e2e_redirect_hop_resolves_private_stops)
    add_test(NAME "nanshe.datapacket.dns_pinning.${scenario}"
        COMMAND nanshe_dns_pinning_test "${scenario}")
    set_tests_properties("nanshe.datapacket.dns_pinning.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;dns_pinning")
endforeach()

# Container self-aliasing lint (native RED at 92795c1: MSVC Debug STL assertion in
# ConnectionAttestation.test.cpp issue_limits). The first test proves the lint detects the
# original defect pattern; the others prove the fixed pattern and the whole tree are clean.
add_test(NAME nanshe.lint.container_aliasing.detects_original_defect
    COMMAND ${CMAKE_COMMAND} -DMODE=expect_flag
        -DFILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/container_aliasing_defect.txt
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_container_aliasing.cmake)
add_test(NAME nanshe.lint.container_aliasing.safe_patterns_not_flagged
    COMMAND ${CMAKE_COMMAND} -DMODE=expect_clean
        -DFILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/container_aliasing_safe.txt
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_container_aliasing.cmake)
add_test(NAME nanshe.lint.container_aliasing.tree_clean
    COMMAND ${CMAKE_COMMAND} -DMODE=scan_tree -DROOT=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_container_aliasing.cmake)
set_tests_properties(nanshe.lint.container_aliasing.detects_original_defect
    nanshe.lint.container_aliasing.safe_patterns_not_flagged
    nanshe.lint.container_aliasing.tree_clean PROPERTIES TIMEOUT 30 LABELS "lint;container_aliasing")

# CP7: offline per-hop redirect revalidation (scripted transport/resolver/clock only; no
# sockets, DNS, TLS or files). Scenario names below must match the binary's --list; the
# registered_scenarios_complete test fails on any drift in either direction.
add_executable(nanshe_redirect_revalidation_test RedirectRevalidation.test.cpp)
target_link_libraries(nanshe_redirect_revalidation_test PRIVATE salix_datapacket)
if(MSVC)
    target_compile_options(nanshe_redirect_revalidation_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_redirect_revalidation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
set(NANSHE_REDIRECT_SCENARIOS
    policy_redirect_status_set
    policy_canon_host_scheme_case
    policy_canon_empty_path
    policy_canon_query_only_gets_root_path
    policy_canon_dot_segments
    policy_canon_percent_normalised
    policy_canon_query_preserved
    policy_canon_idempotent
    policy_canon_rejects_hostile_forms
    policy_loc_absolute_ok
    policy_loc_absolute_case_normalised
    policy_loc_path_absolute_ok
    policy_loc_path_absolute_dot_segments
    policy_loc_http_is_downgrade
    policy_loc_other_schemes
    policy_loc_unsupported_references
    policy_loc_empty_and_oversized
    policy_loc_bad_characters
    policy_loc_malformed_targets
    walk_single_hop_ok
    walk_two_hop_cross_host_ok
    walk_each_redirect_status_accepted
    walk_same_host_path_redirect_ok
    walk_max_redirects_ok
    walk_one_past_max_redirects_refused
    walk_configured_redirect_limit
    walk_zero_redirects_allowed_refuses_first_redirect
    walk_fresh_resolution_every_hop
    walk_dials_only_the_pinned_first_answer
    walk_same_host_dns_change_repins
    walk_same_host_dns_change_to_private_refused
    walk_private_answer_first_hop_never_dials
    walk_private_ranges_refused_on_redirect_hop
    walk_ipv6_answer_refused
    walk_mixed_public_private_answers_refused
    walk_duplicate_and_excess_answers_refused
    walk_resolver_failure_not_found_and_empty
    walk_default_resolver_fails_closed
    walk_default_transport_fails_closed
    walk_peer_substitution_first_hop
    walk_peer_substitution_second_hop
    walk_peer_substitution_to_private_or_garbage
    walk_peer_in_answer_set_but_not_pinned_refused
    walk_tls_chain_untrusted_each_hop
    walk_certificate_hostname_flag_false
    walk_certificate_name_for_other_host
    walk_certificate_name_missing
    walk_downgrade_to_http_refused_before_next_resolution
    walk_other_scheme_refused
    walk_unsupported_location_forms_refused
    walk_location_malformed_forms_refused
    walk_missing_empty_multiple_location
    walk_oversized_or_control_location
    walk_location_on_final_response_refused
    walk_non_redirect_statuses_refused
    walk_loop_direct_self_redirect
    walk_loop_two_cycle_stops_before_third_dial
    walk_loop_canonical_equivalents
    walk_similar_but_distinct_url_is_not_a_loop
    walk_loop_with_non_canonical_manifest_url
    walk_invalid_request_url_never_resolves
    walk_cancel_before_start
    walk_cancel_during_first_connection_stops_chain
    walk_cancel_during_final_connection_refused
    walk_raised_redirect_limit_refused_before_any_resolution
    walk_deadline_expired_during_first_resolution_never_dials
    walk_deadline_expired_during_later_resolution_never_dials
    walk_connect_window_spent_in_resolution_never_dials
    walk_deadline_expired_while_closing_hop_stops_before_next_resolution
    walk_deadline_boundary_exact_total_is_legal
    limits_authority_matches_the_budget
    limits_within_is_never_weaker
    walk_invalid_limits_refused_before_any_resolution_or_dial
    e2e_walker_allowed_more_than_driver_refused_before_any_dial
    e2e_stricter_walker_than_driver_is_admitted
    e2e_unreporting_multi_hop_stream_refused_single_hop_allowed
    observation_bounds_are_exact
    observation_control_and_non_ascii_refused
    walk_hostile_response_metadata_refused_with_bounded_dials
    walk_location_header_forms_refused
    e2e_hostile_metadata_never_becomes_signed_evidence
    walk_cancel_raised_at_every_clock_read_never_dials_after_the_signal
    walk_cancel_raised_by_the_dial_gate_clock_read_blocks_that_dial
    walk_clock_near_uint64_max_does_not_wrap
    walk_clock_regression_at_each_boundary_refused
    policy_resolved_target_is_canonical_fixed_point_bounded_exhaustive
    walk_cancel_is_observed_before_the_clock_at_the_top_of_a_hop
    walk_dns_pin_is_fresh_at_the_final_pre_dial_timestamp_swept
    walk_dns_pin_expiring_on_the_read_that_authorises_the_dial_is_refused
    e2e_stale_pin_at_the_final_timestamp_yields_no_open_and_no_signed_evidence
    walk_dial_count_is_exactly_redirect_limit_plus_one
    walk_connect_timeout_per_hop
    walk_slow_resolution_makes_pin_stale
    walk_resolution_age_boundary_ok
    walk_connect_timeout_exact_boundary_ok
    walk_total_timeout_across_hops
    walk_clock_regression_fails_closed
    walk_connection_refused_on_redirect_hop_closes
    walk_every_open_is_closed_exactly_once
    walk_declared_length_passes_through_from_final_hop_only
    walk_read_only_after_success
    walk_reconnect_resets_state
    e2e_cross_host_redirect_admitted
    e2e_same_host_redirect_admitted
    e2e_three_hop_chain_admitted
    e2e_maximum_chain_admitted
    e2e_chain_over_limit_refused_no_evidence
    e2e_attestation_records_linkage_and_original_request
    e2e_relative_location_preserved_verbatim_in_attestation
    e2e_peer_substitution_mid_chain_refused
    e2e_private_rebind_on_redirect_stops_before_dial
    e2e_downgrade_and_loop_refused
    e2e_tls_evidence_failure_on_redirect_refused
    e2e_cancel_mid_chain_leaves_no_evidence
    e2e_slow_but_legal_chain_admitted
    e2e_slow_chain_times_out_with_no_evidence
    e2e_replayed_chain_evidence_refused
    e2e_evidence_for_other_request_refused
    e2e_tampered_location_breaks_attestation
    e2e_tampered_redirect_status_breaks_attestation
    e2e_default_stack_fails_closed
    pipe_linked_chain_admitted
    pipe_path_absolute_location_linked_admitted
    pipe_unlinked_next_hop_refused
    pipe_non_redirect_status_on_intermediate_refused
    pipe_final_hop_must_not_redirect
    pipe_single_hop_with_redirect_fields_refused
    pipe_location_downgrade_refused
    pipe_location_that_resolves_elsewhere_refused
    pipe_empty_or_unsupported_location_refused
    pipe_non_canonical_later_hop_refused
    pipe_canonical_equivalent_revisit_refused
    pipe_exact_revisit_refused
    pipe_first_hop_must_equal_manifest_url
    pipe_redirect_hop_policy_still_applies
    pipe_redirect_hop_resolution_must_be_fresh
    pipe_hop_count_over_limit_cannot_even_be_signed
    contract_per_hop_revalidation)
foreach(scenario IN LISTS NANSHE_REDIRECT_SCENARIOS)
    add_test(NAME "nanshe.datapacket.redirect.${scenario}"
        COMMAND nanshe_redirect_revalidation_test "${scenario}")
    set_tests_properties("nanshe.datapacket.redirect.${scenario}"
        PROPERTIES TIMEOUT 10 LABELS "datapacket;redirect")
endforeach()
add_test(NAME nanshe.datapacket.redirect.registered_scenarios_complete
    COMMAND nanshe_redirect_revalidation_test --expect-list ${NANSHE_REDIRECT_SCENARIOS})
set_tests_properties(nanshe.datapacket.redirect.registered_scenarios_complete
    PROPERTIES TIMEOUT 10 LABELS "datapacket;redirect;registry")

# M01 portable research core (JSON, HTML text, providers, grounded prompt). No network.
add_executable(nanshe_research_core_test ResearchCore.test.cpp)
target_link_libraries(nanshe_research_core_test PRIVATE nanshe_research nanshe_granite_text_chat)
if(MSVC)
    target_compile_options(nanshe_research_core_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_research_core_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    json_basic json_duplicate_key_refused json_depth_limit json_bad_utf8_refused
    json_lone_surrogate_refused json_nul_escape_refused json_trailing_refused
    json_control_char_refused json_size_limit
    html_drops_script_style_nav html_entities_and_blocks html_unclosed_script_drops_rest
    html_comment_and_cdata_dropped html_truncates_on_utf8_boundary utf8_prefix_boundary
    url_encode_rfc3986 query_bounds wikipedia_request_keyless wikipedia_bad_language_refused
    wikipedia_parse_fixture wikipedia_error_reported brave_unconfigured_builds_nothing
    brave_request_header_bound brave_parse_fixture_marks_unfetchable brave_error_response
    prompt_requires_sources prompt_bounded_1024 prompt_selects_relevant_sentence
    prompt_neutralises_control_tokens prompt_question_too_long injection_heuristic)
    add_test(NAME "nanshe.research.core.${scenario}"
        COMMAND nanshe_research_core_test "${scenario}")
endforeach()

# M01 network-layer tests need the native adapter library (NANSHE_ENABLE_NET).
if(NANSHE_ENABLE_NET)
    # Offline end-to-end DataPacket reading lane with scripted DNS and in-memory hops.
    add_executable(nanshe_research_lane_test ResearchLane.test.cpp
        ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp
        ${PROJECT_SOURCE_DIR}/src/cli/TopicLookup.cpp)
    target_link_libraries(nanshe_research_lane_test PRIVATE nanshe_research nanshe_net nanshe_granite_text_chat)
    if(MSVC)
        target_compile_options(nanshe_research_lane_test PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe_research_lane_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    foreach(scenario IN ITEMS
        e2e_search_read_prompt offline_no_dns_no_dial private_dns_refused_before_dial
        mixed_public_private_dns_refused metadata_dns_refused internal_names_refused_before_dns
        literal_ip_and_http_refused binary_content_refused invalid_utf8_refused
        redirect_to_private_refused redirect_downgrade_refused redirect_followed_and_recorded
        peer_mismatch_refused tls_unverified_refused declared_oversize_refused
        cancelled_before_fetch credential_bound_to_provider_host_only
        credential_cleared_after_failed_search foreign_signer_evidence_refused
        injection_page_is_data chat_tools_topic_lookup_evidence_block
        chat_tools_topic_lookup_failure_is_honest at_most_three_pages)
        add_test(NAME "nanshe.research.lane.${scenario}"
            COMMAND nanshe_research_lane_test "${scenario}")
    endforeach()

    # Automatic natural-language research: controller + operator glue, real worker, scripted net.
    add_executable(nanshe_research_agent_test ResearchAgent.test.cpp
        ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp
        ${PROJECT_SOURCE_DIR}/src/cli/ResearchTurn.cpp)
    target_link_libraries(nanshe_research_agent_test PRIVATE nanshe_research nanshe_net nanshe_core nanshe_adaptive)
    if(MSVC)
        target_compile_options(nanshe_research_agent_test PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe_research_agent_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    foreach(scenario IN ITEMS
        route_rules queries_and_citations online_answer_with_citations offline_no_network
        no_usable_evidence unsupported_model_answer_is_withheld no_model_returns_cited_extracts
        cancel_during_read_and_generation injection_page_stays_data direct_https_address
        model_assisted_route demo three_large_sources_fit_one_stage_call)
        add_test(NAME "nanshe.research.auto.${scenario}"
            COMMAND nanshe_research_agent_test "${scenario}")
        set_tests_properties("nanshe.research.auto.${scenario}" PROPERTIES TIMEOUT 60)
    endforeach()

    if(NANSHE_EXT_ONLINE_RESEARCH)
    # "online_research" extension: request contract, and the invocation example Core can copy.
    add_executable(nanshe_online_research_extension_test OnlineResearchExtension.test.cpp)
    target_link_libraries(nanshe_online_research_extension_test PRIVATE nanshe_ext_online_research_core)
    add_executable(nanshe-ext-online-research-fixture OnlineResearchExtensionFixture.cpp
        ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe-ext-online-research-fixture PRIVATE
        nanshe_ext_online_research_core nanshe_net Threads::Threads)
    foreach(_t nanshe_online_research_extension_test nanshe-ext-online-research-fixture)
        if(MSVC)
            target_compile_options(${_t} PRIVATE /W4 /WX /utf-8)
        else()
            target_compile_options(${_t} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endforeach()
    add_test(NAME nanshe.extension.online_research.contract COMMAND nanshe_online_research_extension_test)
    add_executable(nanshe_investigation_test Investigation.test.cpp ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe_investigation_test PRIVATE nanshe_ext_online_research_core nanshe_net Threads::Threads)
    if(MSVC)
        target_compile_options(nanshe_investigation_test PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe_investigation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nanshe.extension.online_research.investigation COMMAND nanshe_investigation_test)
    add_executable(nanshe-research-detail-demo ResearchDetail.test.cpp ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe-research-detail-demo PRIVATE nanshe_ext_online_research_core nanshe_net Threads::Threads)
    if(MSVC)
        target_compile_options(nanshe-research-detail-demo PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe-research-detail-demo PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nanshe.extension.online_research.detail COMMAND nanshe-research-detail-demo)
    add_executable(nanshe-research-sessions-demo ResearchSessions.test.cpp ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe-research-sessions-demo PRIVATE nanshe_ext_online_research_core nanshe_net Threads::Threads)
    if(MSVC)
        target_compile_options(nanshe-research-sessions-demo PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe-research-sessions-demo PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nanshe.extension.online_research.sessions COMMAND nanshe-research-sessions-demo)
    add_executable(nanshe-research-coverage-demo ResearchCoverage.test.cpp ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe-research-coverage-demo PRIVATE nanshe_ext_online_research_core nanshe_net Threads::Threads)
    if(MSVC)
        target_compile_options(nanshe-research-coverage-demo PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe-research-coverage-demo PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nanshe.extension.online_research.coverage COMMAND nanshe-research-coverage-demo)
    add_executable(nanshe-research-phrasings-demo ResearchPhrasings.test.cpp ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp)
    target_link_libraries(nanshe-research-phrasings-demo PRIVATE nanshe_ext_online_research_core nanshe_net Threads::Threads)
    if(MSVC)
        target_compile_options(nanshe-research-phrasings-demo PRIVATE /W4 /WX /utf-8)
    else()
        target_compile_options(nanshe-research-phrasings-demo PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nanshe.extension.online_research.phrasings COMMAND nanshe-research-phrasings-demo)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME nanshe.extension.online_research.invocation
            COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/integration/online_research/invoke_example.py"
                    $<TARGET_FILE:nanshe-ext-online-research-fixture>)
        set_tests_properties(nanshe.extension.online_research.invocation PROPERTIES TIMEOUT 120)
    endif()
    endif()

    if(NOT WIN32)
        # REAL OpenSSL transport against an in-process loopback TLS server with runtime certs.
        add_executable(nanshe_net_transport_test NetTransport.test.cpp)
        target_link_libraries(nanshe_net_transport_test PRIVATE nanshe_net OpenSSL::SSL OpenSSL::Crypto)
        target_compile_options(nanshe_net_transport_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
        foreach(scenario IN ITEMS
            tls_ok_content_length tls_untrusted_ca_sends_no_request tls_hostname_mismatch_sends_no_request
            chunked_body gzip_refused length_and_chunked_refused conflicting_lengths_refused
            obs_fold_refused header_too_large interim_100_then_200 redirect_location_reported
            close_delimited_with_close_notify truncation_without_close_notify_refused
            short_content_length_refused response_stall_times_out total_deadline_bounds_slow_drip
            cancel_interrupts_wait connect_refused bad_dial_refused header_binding_scoped_to_host
            header_binding_validation driver_declared_oversize_refused driver_streamed_oversize_refused
            driver_ok_real_bytes system_resolver_real_os_lookup production_fetcher_refuses_loopback_dns)
            add_test(NAME "nanshe.net.transport.${scenario}"
                COMMAND nanshe_net_transport_test "${scenario}")
            set_tests_properties("nanshe.net.transport.${scenario}" PROPERTIES TIMEOUT 30)
        endforeach()
    endif()
endif()

# M01 real llama.cpp decode through the operator CLI, SYNTHETIC weights (POSIX dev builds).
if(NANSHE_ENABLE_NET AND NANSHE_ENABLE_LLAMA AND NOT WIN32)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME nanshe.research.synthetic_granite_llama_smoke
            COMMAND "${CMAKE_COMMAND}"
                "-DNANSHE_CLI:FILEPATH=$<TARGET_FILE:nanshe-research>"
                "-DNANSHE_PYTHON:FILEPATH=${Python3_EXECUTABLE}"
                "-DNANSHE_VENDOR:PATH=${PROJECT_SOURCE_DIR}/vendor/llama-cpp"
                "-DNANSHE_GENERATOR:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/tools/make_synthetic_granite_gguf.py"
                "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/SyntheticGraniteSmoke.cmake")
        set_tests_properties(nanshe.research.synthetic_granite_llama_smoke PROPERTIES TIMEOUT 300)
        add_test(NAME nanshe.adaptive.synthetic_granite_real_llama_continuation
            COMMAND "${CMAKE_COMMAND}"
                "-DNANSHE_CLI:FILEPATH=$<TARGET_FILE:nanshe-research>"
                "-DNANSHE_PYTHON:FILEPATH=${Python3_EXECUTABLE}"
                "-DNANSHE_VENDOR:PATH=${PROJECT_SOURCE_DIR}/vendor/llama-cpp"
                "-DNANSHE_GENERATOR:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/tools/make_synthetic_granite_gguf.py"
                "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/SyntheticGraniteAdaptive.cmake")
        set_tests_properties(nanshe.adaptive.synthetic_granite_real_llama_continuation PROPERTIES TIMEOUT 300)
        add_test(NAME nanshe.bicp.synthetic_granite_real_llama_cli
            COMMAND "${CMAKE_COMMAND}"
                "-DNANSHE_CLI:FILEPATH=$<TARGET_FILE:nanshe-research>"
                "-DNANSHE_PYTHON:FILEPATH=${Python3_EXECUTABLE}"
                "-DNANSHE_VENDOR:PATH=${PROJECT_SOURCE_DIR}/vendor/llama-cpp"
                "-DNANSHE_GENERATOR:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/tools/make_synthetic_granite_gguf.py"
                "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/SyntheticBicpCli.cmake")
        set_tests_properties(nanshe.bicp.synthetic_granite_real_llama_cli PROPERTIES TIMEOUT 300 LABELS "bicp")
        # Automatic research: its stage prompt on the real llama.cpp path (synthetic weights).
        add_executable(nanshe_research_agent_llama_test ResearchAgent.test.cpp
            ${PROJECT_SOURCE_DIR}/src/cli/LiveReadingPort.cpp
            ${PROJECT_SOURCE_DIR}/src/cli/ResearchTurn.cpp
            ${PROJECT_SOURCE_DIR}/src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe_research_agent_llama_test PRIVATE
            nanshe_research nanshe_net nanshe_llama_engine nanshe_core nanshe_adaptive nanshe_gpu_policy)
        target_compile_definitions(nanshe_research_agent_llama_test PRIVATE NANSHE_AGENT_REAL_ENGINE=1)
        target_compile_options(nanshe_research_agent_llama_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
        add_test(NAME nanshe.research.auto.synthetic_granite_real_llama
            COMMAND "${CMAKE_COMMAND}"
                "-DNANSHE_TEST:FILEPATH=$<TARGET_FILE:nanshe_research_agent_llama_test>"
                "-DNANSHE_PYTHON:FILEPATH=${Python3_EXECUTABLE}"
                "-DNANSHE_VENDOR:PATH=${PROJECT_SOURCE_DIR}/vendor/llama-cpp"
                "-DNANSHE_GENERATOR:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/tools/make_synthetic_granite_gguf.py"
                "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/SyntheticResearchAgent.cmake")
        set_tests_properties(nanshe.research.auto.synthetic_granite_real_llama PROPERTIES TIMEOUT 300)
    endif()
endif()

# NANSHE-INTERRUPTIBLE-INFERENCE-M01: cancellation on the REAL llama.cpp runtime, SYNTHETIC weights.
if(NANSHE_ENABLE_LLAMA AND NOT WIN32)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_executable(nanshe_synthetic_cancellation_test SyntheticGraniteCancellation.test.cpp
            ${PROJECT_SOURCE_DIR}/src/engine/llama/GraniteConversationEngine.cpp)
        target_link_libraries(nanshe_synthetic_cancellation_test PRIVATE nanshe_llama_engine nanshe_core Threads::Threads)
        target_compile_options(nanshe_synthetic_cancellation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
        add_test(NAME nanshe.cancellation.synthetic_granite_real_llama
            COMMAND "${CMAKE_COMMAND}"
                "-DNANSHE_TEST:FILEPATH=$<TARGET_FILE:nanshe_synthetic_cancellation_test>"
                "-DNANSHE_PYTHON:FILEPATH=${Python3_EXECUTABLE}"
                "-DNANSHE_VENDOR:PATH=${PROJECT_SOURCE_DIR}/vendor/llama-cpp"
                "-DNANSHE_GENERATOR:FILEPATH=${CMAKE_CURRENT_SOURCE_DIR}/tools/make_synthetic_granite_gguf.py"
                "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/SyntheticGraniteCancellation.cmake")
        set_tests_properties(nanshe.cancellation.synthetic_granite_real_llama PROPERTIES TIMEOUT 300 LABELS "cancellation")
    endif()
endif()

# Offline VCCC research-consignment intake (NANSHE-DOT-BLUEPRINT-EXECUTION-M01): fake VCCC
# producer reproducing VCCC's published formats, in-memory and real-folder deliveries,
# full request -> approve -> quarantine -> inspect -> package -> deliver -> staged answer.
add_executable(nanshe_consignment_test Consignment.test.cpp)
target_link_libraries(nanshe_consignment_test PRIVATE nanshe_consignment)
target_compile_definitions(nanshe_consignment_test PRIVATE
    NANSHE_VCCC_REPORT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/vccc/vccc_partial_report_dev_024207c.txt")
if(MSVC)
    target_compile_options(nanshe_consignment_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_consignment_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    consignment_manifest_canonical_matches_vccc_digest
    consignment_manifest_rejects_unsafe_or_noncanonical
    consignment_need_proposals_are_untrusted_suggestions
    consignment_report_parses_real_vccc_text
    consignment_report_rejects_malformed
    consignment_end_to_end_request_to_staged_answer
    consignment_end_to_end_through_real_worker
    consignment_partial_only_accepted_items_admitted
    consignment_forged_or_unknown_approval_refused
    consignment_manifest_tampering_refused
    consignment_stale_pinned_digest_refused
    consignment_duplicate_delivery_idempotent_and_replay_refused
    consignment_ledger_persists_across_sessions
    consignment_ledger_tampering_fails_closed
    consignment_wrong_source_or_correlation_refused
    consignment_truncated_oversized_or_altered_packets_refused
    consignment_unexpected_or_missing_packets_refused
    consignment_retry_timeout_and_cancel
    consignment_scanner_unsupported_admits_nothing
    consignment_folder_source_refuses_unsafe_deliveries
    consignment_injected_text_stays_passive_data
)
    add_test(NAME nanshe.consignment.${scenario} COMMAND nanshe_consignment_test ${scenario})
    set_tests_properties(nanshe.consignment.${scenario} PROPERTIES TIMEOUT 30 LABELS "consignment")
endforeach()

if(NANSHE_ENABLE_NET AND NOT WIN32 AND DEFINED NANSHE_VCCC_CONSIGN AND DEFINED NANSHE_VCCC_FIXTURES)
    add_test(NAME nanshe.consignment.real_vccc_interop
        COMMAND "${CMAKE_COMMAND}"
            "-DNANSHE_CLI:FILEPATH=$<TARGET_FILE:nanshe-research>"
            "-DNANSHE_VCCC:FILEPATH=${NANSHE_VCCC_CONSIGN}"
            "-DNANSHE_FIXTURES:PATH=${NANSHE_VCCC_FIXTURES}"
            "-DNANSHE_WORK:PATH=${CMAKE_CURRENT_BINARY_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/RealVcccInterop.cmake")
    set_tests_properties(nanshe.consignment.real_vccc_interop PROPERTIES TIMEOUT 120 LABELS "consignment;interop")
endif()

# Operator-named local sources: root confinement, link refusal, size/type/content rules.
add_executable(nanshe_operator_sources_test OperatorSources.test.cpp)
target_link_libraries(nanshe_operator_sources_test PRIVATE nanshe_operator_sources)
if(MSVC)
    target_compile_options(nanshe_operator_sources_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_operator_sources_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS opsrc_admits_inside_root_with_modality opsrc_refuses_escape_size_type_and_content
                          opsrc_refuses_links opsrc_resolve_folder_and_read_bounded
                          opsrc_windows_reserved_device_names_classified opsrc_reserved_device_names_refused_before_filesystem)
    add_test(NAME nanshe.operator_sources.${scenario} COMMAND nanshe_operator_sources_test ${scenario})
    set_tests_properties(nanshe.operator_sources.${scenario} PROPERTIES TIMEOUT 30 LABELS "bicp;consignment")
endforeach()

# Shared operator commands used by nanshe-research and the Windows chat-tools adapter: the real
# InferenceWorker with a fake typed engine, real temporary folders, a fake VCCC delivery.
add_executable(nanshe_operator_session_test OperatorSession.test.cpp)
target_link_libraries(nanshe_operator_session_test PRIVATE nanshe_operator_session salix_datapacket)
target_compile_definitions(nanshe_operator_session_test PRIVATE
    NANSHE_VCCC_EXCHANGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/vccc/exchange_dev_3c73867")
if(MSVC)
    target_compile_options(nanshe_operator_session_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_operator_session_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS opsess_staged_over_local_files_records_once opsess_only_its_commands_are_consumed
                          opsess_refusals_fail_closed opsess_request_issue_manifest_only_and_consignment_flow
                          opsess_persistent_ledger_mode opsess_cancel_during_staged_task
                          opsess_real_vccc_exchange_ack opsess_ack_forgeries_refused ack_parser_strict
                          opsess_show_reference_parser)
    add_test(NAME nanshe.operator_session.${scenario} COMMAND nanshe_operator_session_test ${scenario})
    set_tests_properties(nanshe.operator_session.${scenario} PROPERTIES TIMEOUT 60 LABELS "bicp;consignment")
endforeach()

# BICP first vertical slice (NANSHE-BICP-CLI-IMPLEMENT-M01): fake stage runner + fake clock and
# the real worker stage seam with a fake typed engine. No model, OS, network or file I/O.
add_executable(nanshe_bicp_test Bicp.test.cpp)
target_link_libraries(nanshe_bicp_test PRIVATE nanshe_bicp nanshe_core)
if(MSVC)
    target_compile_options(nanshe_bicp_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_bicp_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    bicp_admission_rejects_non_text
    bicp_span_checks_stale_bounds_utf8
    bicp_segment_code_at_function_boundaries
    bicp_segment_markdown_and_long_line_fragments
    bicp_survey_relations_and_conflicts
    bicp_parse_observations_validates_untrusted_reply
    bicp_artifact_store_integrity
    bicp_ledger_reserves_synthesis_and_checks_counters
    bicp_two_source_cxx_definition_use_completed
    bicp_no_recheck_when_not_needed
    bicp_long_document_selects_relevant_and_reports_coverage
    bicp_long_document_all_read_with_larger_budget
    bicp_research_snapshot_exact_quotes
    bicp_call_budget_exhaustion_partial
    bicp_sample_budget_exhaustion_fails_honestly
    bicp_cancel_during_first_stage
    bicp_cancel_before_start_runs_nothing
    bicp_stale_source_dropped_not_reread
    bicp_question_and_source_refusals
    bicp_rejected_citations_are_not_published
    bicp_partial_synthesis_is_partial
    bicp_failed_synthesis_falls_back_to_evidence_table
    bicp_deadline_stops_observing_keeps_synthesis
    bicp_cross_source_conflict_rechecked_and_qualified
    bicp_source_instructions_stay_literal_data
    bicp_unverified_answer_citations_reported
    bicp_worker_stage_seam_bounds_and_routing
    bicp_worker_records_one_finished_exchange
    bicp_worker_runner_propagates_cancel
)
    add_test(NAME nanshe.bicp.${scenario} COMMAND nanshe_bicp_test ${scenario})
    set_tests_properties(nanshe.bicp.${scenario} PROPERTIES TIMEOUT 30 LABELS "bicp")
endforeach()

# NANSHE-INTERRUPTIBLE-INFERENCE-M01: request-scoped cancellation through the real worker with a
# scripted typed engine (queued, active, duplicate/concurrent, cancel-vs-Final, cross-request
# regression, stale instance, callback, pressure, residency, bounded history, shutdown).
add_executable(nanshe_request_cancellation_test RequestCancellation.test.cpp)
target_link_libraries(nanshe_request_cancellation_test PRIVATE nanshe_core Threads::Threads)
if(MSVC)
    target_compile_options(nanshe_request_cancellation_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_request_cancellation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS rc01_unknown_zero_future_and_wrong_instance rc02_cancel_queued_before_start
        rc03_cancel_active_mid_decode_keeps_exact_prefix rc04_duplicate_and_concurrent_cancel
        rc05_cancel_after_completion_changes_nothing rc06_cancel_vs_final_race_reports_completed
        rc07_no_cross_request_cancellation rc08_stale_ticket_from_previous_worker rc09_cancel_from_worker_callback
        rc10_resource_pressure_is_partial_not_cancelled rc11_same_resident_model_serves_after_cancel
        rc12_terminal_history_is_bounded rc13_record_jobs rc14_legacy_engine_running_is_not_cancellable
        rc15_legacy_wrappers_stay_scoped rc16_shutdown_settles_every_request)
    add_test(NAME "nanshe.cancellation.${scenario}" COMMAND nanshe_request_cancellation_test "${scenario}")
    set_tests_properties("nanshe.cancellation.${scenario}" PROPERTIES TIMEOUT 60 LABELS "cancellation")
endforeach()

# NANSHE-NSH2 Phase A (DOT R10): deterministic cancellation after dequeue and before the engine
# starts, through the real worker's immutable test observer and a scripted engine-entry barrier.
add_executable(nanshe_worker_prestart_cancellation_test WorkerPreStartCancellation.test.cpp)
target_link_libraries(nanshe_worker_prestart_cancellation_test PRIVATE nanshe_core Threads::Threads)
if(MSVC)
    target_compile_options(nanshe_worker_prestart_cancellation_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_worker_prestart_cancellation_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS ps01_cancel_after_dequeue_before_engine ps02_queued_cancel_before_pickup
        ps03_no_cancel_entry_control ps04_engine_entry_cancel_is_one_call ps05_duplicate_cancel_before_start
        ps06_concurrent_cancel_before_start ps07_late_cancel_after_completion ps08_flag_installed_then_completion_wins
        ps09_wrong_and_stale_controls_before_start ps10_seam_empty_by_default ps11_teardown_releases_held_barrier
        ps12_watchdog_bounds_unreleased_barrier)
    add_test(NAME "nanshe.cancellation.prestart.${scenario}" COMMAND nanshe_worker_prestart_cancellation_test "${scenario}")
    set_tests_properties("nanshe.cancellation.prestart.${scenario}" PROPERTIES TIMEOUT 60 LABELS "cancellation")
endforeach()

# NANSHE-NSH2 portable Phase B (DOT NANSHE-NSH2-R02-DOT-PLAYBOOK-B01): Profile 1 contract cases.
# The Profile 1 unit is compiled into this test only: no library target, no shipping dependency.
add_executable(nanshe_nsh2_r02_contract_test Nsh2Profile1Contract.test.cpp
    ${PROJECT_SOURCE_DIR}/src/transport/Nsh2Profile1.cpp)
target_include_directories(nanshe_nsh2_r02_contract_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(nanshe_nsh2_r02_contract_test PRIVATE nanshe_core nanshe_transport_v2 salix_datapacket Threads::Threads)
if(MSVC)
    target_compile_options(nanshe_nsh2_r02_contract_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_nsh2_r02_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS qa001.typed_table qa001.normalised_shapes qa001.fail_closed_origin
        qa001.atomic_cancel_pairs qa001.staged_compat qa001.worker_terminal_truth
        qa001.ticket_origin_binding qa001.worker_instance_binding
        arch002.accepted_lost arch002.refusal9_epoch arch002.ack_requires_end
        arch002.trailing_preserves_final arch002.crossing_ack_order arch002.fresh_epoch_no_replay
        arch002.mock_peer_grammar arch002.refusal9_bytes arch002.receipt_end_consumer
        arch002.crossing_transcript_consumer arch002.order_gates_receipt
        sec002.future_not_retired sec002.retire_ticket_match sec002.seal_before_envelope
        sec002.tie_at_deadline sec002.cancel_click_clock sec002.quarantine_monitor_stop
        sec002.proof_before_next_submit sec002.deadline_dispatch sec002.stop_wake_path
        sec002.clock_domains_independent sec002.unbound_worker_holds)
    add_test(NAME "nanshe.nsh2.r02.${scenario}" COMMAND nanshe_nsh2_r02_contract_test "${scenario}")
    set_tests_properties("nanshe.nsh2.r02.${scenario}" PROPERTIES TIMEOUT 60 LABELS "nsh2")
endforeach()

# Adaptive inference portable gate (DOT A01-A08, A10-A12 portable rows); scripted backend.
# NANSHE-RESPONSE-DELIVERY-2X-M01: the doubled effective response ceiling (adaptive grant
# tokens + deadline), exact delivery above the old ceiling, honest Partial above the new one,
# UTF-8, cancellation, byte gate, NSH1 v1 reply and the worker path. Model-free.
add_executable(nanshe_response_ceiling_test ResponseCeiling.test.cpp)
target_link_libraries(nanshe_response_ceiling_test PRIVATE nanshe_core nanshe_transport_v2)
if(MSVC)
    target_compile_options(nanshe_response_ceiling_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_response_ceiling_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS rd2x_grant_table_exactly_doubled rd2x_effective_reach_exactly_doubled
        rd2x_same_tokens_per_second_assumption rd2x_context_not_inflated_and_still_binds
        rd2x_quickchat_longer_than_old_ceiling_completes rd2x_explain_longer_than_old_ceiling_completes
        rd2x_above_new_ceiling_is_partial_never_completed rd2x_utf8_split_across_continuation_and_at_ceiling
        rd2x_eridu_cpu_throughput_code_answer_completes rd2x_deadline_still_reports_partial
        rd2x_cancellation_past_old_ceiling rd2x_byte_ceiling_partial_not_silent
        rd2x_chat_tools_byte_ceiling_not_binding rd2x_pipe_clamped_by_vccc_header_wait
        rd2x_v1_reply_carries_doubled_answer rd2x_worker_delivers_long_answer_end_to_end
        rd2x_typed_worker_v1_canonical_composition
        rd2x_analysis_plan_states_reachable_total rd2x_native_probe_prompt_is_explain rd2x_legacy_budget_unchanged)
    add_test(NAME "nanshe.response_ceiling.${scenario}" COMMAND nanshe_response_ceiling_test "${scenario}")
    set_tests_properties("nanshe.response_ceiling.${scenario}" PROPERTIES TIMEOUT 60 LABELS "adaptive")
endforeach()
# D-B02-5 telemetry (P1 completion record, P2 fence coverage): body-free, no wire change.
foreach(scenario IN ITEMS b02_record_completed_unmarked b02_record_partial_marked b02_record_over_limit_completed
        b02_record_error_no_body b02_record_never_contains_body b02_record_unknown_enum b02_record_field_order_stable
        b02_fence_coverage_known_unlabelled b02_fence_coverage_unclosed_and_bound)
    add_test(NAME "nanshe.response_ceiling.${scenario}" COMMAND nanshe_response_ceiling_test "${scenario}")
    set_tests_properties("nanshe.response_ceiling.${scenario}" PROPERTIES TIMEOUT 60 LABELS "adaptive;telemetry")
endforeach()
# D-B02-5 P4: the configure-time source-identity function on scratch Git roots (see the top).
foreach(provenance_case IN ITEMS clean unknown)
    add_test(NAME "nanshe.telemetry.source_${provenance_case}"
        COMMAND "${CMAKE_COMMAND}" "-DNANSHE_ROOT=${PROJECT_SOURCE_DIR}" "-DNANSHE_PROVENANCE_CASE=${provenance_case}"
                "-DNANSHE_PROVENANCE_SCRATCH=${CMAKE_CURRENT_BINARY_DIR}/telemetry_source_${provenance_case}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt")
    set_tests_properties("nanshe.telemetry.source_${provenance_case}" PROPERTIES TIMEOUT 120 LABELS "telemetry")
endforeach()

add_executable(nanshe_adaptive_test AdaptiveInference.test.cpp)
target_link_libraries(nanshe_adaptive_test PRIVATE nanshe_core nanshe_transport_v2)
if(MSVC)
    target_compile_options(nanshe_adaptive_test PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(nanshe_adaptive_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
foreach(scenario IN ITEMS
    a02_eog_before_cap_completed a02_cap_without_eog_partial_total_tokens a02_context_limit_partial
    a02_empty_eog_failed a02_mid_decode_failure_partial_prefix a02_sample_failure_failed
    a02_invalid_utf8_clean_abort a02_invalid_token_clean_abort a02_split_utf8_committed_exactly
    a02_torn_utf8_at_cap_withheld a02_output_bytes_cap_on_code_point_boundary a02_deadline_partial
    a02_eog_with_incomplete_code_is_partial a03_continuation_completes_exactly
    a03_slice_boundary_token_decoded_once a03_max_continuations_bounded
    a03_no_continuation_after_eog a03_no_continuation_at_deadline a03_unproductive_repeat_declined
    a03_empty_slice_declined a05_cancel_before_first_sample a05_cancel_at_continuation_gate
    a05_pressure_stops_cooperatively structure_checks projection_short_unchanged
    projection_long_excerpt_fits_history projection_incomplete_marked a01_hi_is_cheap_quick_chat
    a01_intent_classifier a04_plan_code_and_near_limit a04_zero_room_refused a04_ceilings_bind
    legacy_plan_semantics a06_thread_targets a06_reserves_and_room
    a06_stale_or_unknown_is_not_headroom a06_model_does_not_fit_refused_before_load
    a06_unknown_memory_admits_with_warning_or_refuses_by_policy a07_gpu_layers_never_raised
    a07_gpu_headroom_strict_vs_fallback a11_single_lease_busy a05_worker_typed_partial_reported a05_worker_cancel_active_observed a07_worker_submit_options_reach_engine a08_v1_reply_with_verified_footer_bounded a12_status_tokens_and_operator_notes cp08_unfenced_code_and_prose_checks cp08_eog_prose_answer_to_code_request_completes cp08_projection_closes_open_fence cp08_legacy_plan_reports_budget cp08_context_note a08_v1_codec_boundaries_unchanged
    a08_v2_roundtrip_sizes a08_v2_negotiated_low_cap_enforced a08_v2_split_multibyte_staged
    a08_v2_rejects_tampering_and_missing_final a08_v2_final_combinations
    a08_legacy_v1_delivery_bounded_and_marked a12_sdl2_fixture_layer_trace)
    add_test(NAME "nanshe.adaptive.${scenario}"
        COMMAND nanshe_adaptive_test "${scenario}")
endforeach()
