cmake_minimum_required(VERSION 3.15)
project(nanshe_windows_research LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "nanshe_windows_research is a Windows-only pilot")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(NANSHE_BUILD_RUNTIME OFF CACHE BOOL "M01 research pilot keeps runtime OFF" FORCE)
set(NANSHE_ENABLE_LLAMA OFF CACHE BOOL "M01 research pilot keeps llama OFF" FORCE)
set(NANSHE_CUDA_BUILD OFF CACHE BOOL "M01 research pilot keeps CUDA OFF" FORCE)
set(NANSHE_ENABLE_NET ON CACHE BOOL "M01 research pilot needs nanshe_net for scripted LiveReadingFetcher" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Root tests stay out of the standalone research build" FORCE)
option(NANSHE_ENABLE_PDFIUM "Link an owner-approved pinned PDFium for isolated text extraction" OFF)
set(NANSHE_PDFIUM_ROOT "" CACHE PATH "Approved PDFium root containing include/ and lib/")

get_filename_component(NANSHE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../.." ABSOLUTE)
add_subdirectory("${NANSHE_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/nanshe_root")

if(NOT TARGET nanshe_research OR NOT TARGET salix_datapacket OR NOT TARGET nanshe_net)
    message(FATAL_ERROR "standalone research build requires nanshe_research, salix_datapacket and nanshe_net")
endif()

# Existing WinHTTP adapter uses a spelling the Windows SDK does not define.
# Map it to the SDK name on that imported target only. TLS checks are unchanged.
# This does not edit portable net source or root CMake.
target_compile_definitions(nanshe_net PRIVATE
    WINHTTP_CALLBACK_STATUS_FLAG_INVALID_CN=WINHTTP_CALLBACK_STATUS_FLAG_CERT_CN_INVALID)

add_library(nanshe_windows_research STATIC
    ResearchPilot.cpp
    PrivateQuarantine.cpp
    InspectionBroker.cpp
    PdfBroker.cpp
    PdfiumExtract.cpp
    PdfiumPackage.cpp
    PdfConsumer.cpp
    PdfBatch.cpp
    PdfJournal.cpp
    PdfUntrusted.cpp
    PdfOperator.cpp
    ExtensionHost.cpp)
target_include_directories(nanshe_windows_research PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_features(nanshe_windows_research PUBLIC cxx_std_17)
target_link_libraries(nanshe_windows_research PUBLIC nanshe_research salix_datapacket nanshe_net bcrypt advapi32 userenv kernel32)
target_compile_definitions(nanshe_windows_research PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    target_compile_options(nanshe_windows_research PRIVATE /W4 /WX /utf-8)
endif()
if(NANSHE_ENABLE_PDFIUM)
    if(NOT NANSHE_PDFIUM_ROOT OR NOT EXISTS "${NANSHE_PDFIUM_ROOT}/include/fpdfview.h")
        message(FATAL_ERROR "NANSHE_ENABLE_PDFIUM requires an approved NANSHE_PDFIUM_ROOT with include/fpdfview.h")
    endif()
    target_include_directories(nanshe_windows_research PUBLIC "${NANSHE_PDFIUM_ROOT}/include")
    target_compile_definitions(nanshe_windows_research PUBLIC NANSHE_PDFIUM_ENABLED)
    if(EXISTS "${NANSHE_PDFIUM_ROOT}/lib/pdfium.dll.lib")
        target_link_libraries(nanshe_windows_research PUBLIC "${NANSHE_PDFIUM_ROOT}/lib/pdfium.dll.lib")
        target_compile_definitions(nanshe_windows_research PUBLIC COMPONENT_BUILD)
    elseif(EXISTS "${NANSHE_PDFIUM_ROOT}/lib/pdfium.lib")
        target_link_libraries(nanshe_windows_research PUBLIC "${NANSHE_PDFIUM_ROOT}/lib/pdfium.lib")
    else()
        message(FATAL_ERROR "approved PDFium import library not found under NANSHE_PDFIUM_ROOT/lib")
    endif()
    target_link_libraries(nanshe_windows_research PUBLIC advapi32 gdi32 user32 winmm)
endif()

enable_testing()
add_executable(nanshe_windows_research_tests
    ResearchPilotTests.cpp
    "${NANSHE_ROOT}/src/cli/LiveReadingPort.cpp")
target_include_directories(nanshe_windows_research_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_research_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\"")
target_link_libraries(nanshe_windows_research_tests PRIVATE nanshe_windows_research)
if(MSVC)
    target_compile_options(nanshe_windows_research_tests PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_windows_research_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

set(_m01_cases
    consent_text
    offline_no_calls
    expired_or_wrong_scope
    selection_bound
    limits_cancel
    inject_inert)
foreach(_case IN LISTS _m01_cases)
    add_test(NAME "nanshe.win_research.m01_${_case}"
             COMMAND nanshe_windows_research_tests "${_case}")
endforeach()

add_executable(nanshe_windows_quarantine_tests QuarantineTests.cpp)
target_include_directories(nanshe_windows_quarantine_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_quarantine_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nanshe_windows_quarantine_tests PRIVATE nanshe_windows_research)
if(MSVC)
    target_compile_options(nanshe_windows_quarantine_tests PRIVATE /W4 /WX /utf-8)
endif()

set(_m02_cases
    exact_readback
    nonregular_refusal
    collision_no_overwrite
    identity_mismatch
    scanner_categories
    unavailable_holds
    deadline_cleanup)
foreach(_case IN LISTS _m02_cases)
    add_test(NAME "nanshe.win_research.m02_${_case}"
             COMMAND nanshe_windows_quarantine_tests "${_case}")
endforeach()

add_executable(nanshe_windows_pdf_worker PdfWorkerMain.cpp)
target_include_directories(nanshe_windows_pdf_worker PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_link_libraries(nanshe_windows_pdf_worker PRIVATE nanshe_windows_research)
if(MSVC)
    target_compile_options(nanshe_windows_pdf_worker PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_windows_pdf_worker PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
    add_custom_command(TARGET nanshe_windows_pdf_worker POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_worker>/icudtl.dat")
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
    add_custom_command(TARGET nanshe_windows_pdf_worker POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${NANSHE_PDFIUM_ROOT}/bin"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_worker>")
endif()

add_executable(nanshe_windows_pdf_tests PdfTests.cpp)
target_include_directories(nanshe_windows_pdf_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_pdf_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nanshe_windows_pdf_tests PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_pdf_tests nanshe_windows_pdf_worker)
if(MSVC)
    target_compile_options(nanshe_windows_pdf_tests PRIVATE /W4 /WX /utf-8)
endif()

set(_m03_cases
    approval_before_launch
    unavailable_sandbox
    good_text
    malformed_output
    timeout_retire
    cancel_retire
    over_budget
    no_authority)
foreach(_case IN LISTS _m03_cases)
    add_test(NAME "nanshe.win_research.m03_${_case}"
             COMMAND nanshe_windows_pdf_tests "${_case}")
endforeach()

add_executable(nanshe_windows_pdf_operator PdfOperatorMain.cpp)
target_include_directories(nanshe_windows_pdf_operator PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_link_libraries(nanshe_windows_pdf_operator PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_pdf_operator nanshe_windows_pdf_worker)
if(MSVC)
    target_compile_options(nanshe_windows_pdf_operator PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_windows_pdf_operator PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
add_custom_command(TARGET nanshe_windows_pdf_operator POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:nanshe_windows_pdf_worker>"
        "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator>/nanshe_windows_pdf_worker.exe")
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
    add_custom_command(TARGET nanshe_windows_pdf_operator POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator>/icudtl.dat")
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
    add_custom_command(TARGET nanshe_windows_pdf_operator POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${NANSHE_PDFIUM_ROOT}/bin"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator>")
endif()

add_executable(nanshe_windows_pdf_operator_tests OperatorTests.cpp)
target_include_directories(nanshe_windows_pdf_operator_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_pdf_operator_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nanshe_windows_pdf_operator_tests PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_pdf_operator_tests nanshe_windows_pdf_worker nanshe_windows_pdf_operator)
if(MSVC)
    target_compile_options(nanshe_windows_pdf_operator_tests PRIVATE /W4 /WX /utf-8)
endif()
add_custom_command(TARGET nanshe_windows_pdf_operator_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:nanshe_windows_pdf_worker>"
        "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator_tests>/nanshe_windows_pdf_worker.exe")
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
    add_custom_command(TARGET nanshe_windows_pdf_operator_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator_tests>/icudtl.dat")
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
    add_custom_command(TARGET nanshe_windows_pdf_operator_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${NANSHE_PDFIUM_ROOT}/bin"
            "$<TARGET_FILE_DIR:nanshe_windows_pdf_operator_tests>")
endif()

add_test(NAME "nanshe.win_research.pdfium_operator_help"
         COMMAND nanshe_windows_pdf_operator_tests operator_help)
add_test(NAME "nanshe.win_research.pdfium_operator_held"
         COMMAND nanshe_windows_pdf_operator_tests operator_held)

add_library(nanshe_extensions STATIC
    "${NANSHE_ROOT}/src/extensions/ExtensionApi.cpp")
target_include_directories(nanshe_extensions PUBLIC
    "${NANSHE_ROOT}/src"
    "${NANSHE_ROOT}/src/extensions")
target_compile_features(nanshe_extensions PUBLIC cxx_std_17)
target_link_libraries(nanshe_extensions PUBLIC nanshe_windows_research)
if(MSVC)
    target_compile_options(nanshe_extensions PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_extensions PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

add_executable(nanshe_extension_adapter
    "${NANSHE_ROOT}/src/extensions/ExtensionAdapterMain.cpp")
target_link_libraries(nanshe_extension_adapter PRIVATE nanshe_extensions)
add_dependencies(nanshe_extension_adapter nanshe_windows_pdf_worker)
if(MSVC)
    target_compile_options(nanshe_extension_adapter PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_extension_adapter PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

add_executable(nanshe_extension_adapter_tests
    "${NANSHE_ROOT}/src/extensions/ExtensionAdapterTests.cpp")
target_link_libraries(nanshe_extension_adapter_tests PRIVATE nanshe_extensions)
if(MSVC)
    target_compile_options(nanshe_extension_adapter_tests PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_extension_adapter_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

set(_adapter_cases
    adapter_help
    adapter_notes
    adapter_disable_refuse
    adapter_status
    adapter_research_unregistered
    adapter_research_register
    adapter_demo
    adapter_files_list
    adapter_files_read
    adapter_files_search
    adapter_files_escape
    adapter_files_disable
    adapter_files_demo
    adapter_context_overview
    adapter_context_lookup
    adapter_context_unknown
    adapter_context_escape
    adapter_context_disable
    adapter_context_demo
    adapter_git_status
    adapter_git_disable
    adapter_git_demo
    adapter_git_security
    adapter_evidence_disable
    adapter_evidence_demo
    adapter_integrity_disable
    adapter_integrity_demo
    adapter_integrity_security)
foreach(_case IN LISTS _adapter_cases)
    add_test(NAME "nanshe.win_research.pdfium_${_case}"
             COMMAND nanshe_extension_adapter_tests "${_case}")
endforeach()

add_executable(nanshe_windows_extension_host ExtensionHostMain.cpp)
target_include_directories(nanshe_windows_extension_host PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_link_libraries(nanshe_windows_extension_host PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_extension_host nanshe_windows_pdf_worker nanshe_windows_pdf_operator)
if(MSVC)
    target_compile_options(nanshe_windows_extension_host PRIVATE /W4 /WX /utf-8)
    target_compile_definitions(nanshe_windows_extension_host PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
add_custom_command(TARGET nanshe_windows_extension_host POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:nanshe_windows_pdf_worker>"
        "$<TARGET_FILE_DIR:nanshe_windows_extension_host>/nanshe_windows_pdf_worker.exe")
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
    add_custom_command(TARGET nanshe_windows_extension_host POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
            "$<TARGET_FILE_DIR:nanshe_windows_extension_host>/icudtl.dat")
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
    add_custom_command(TARGET nanshe_windows_extension_host POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${NANSHE_PDFIUM_ROOT}/bin"
            "$<TARGET_FILE_DIR:nanshe_windows_extension_host>")
endif()

add_executable(nanshe_windows_extension_tests ExtensionTests.cpp)
target_include_directories(nanshe_windows_extension_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_extension_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nanshe_windows_extension_tests PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_extension_tests nanshe_windows_pdf_worker nanshe_windows_pdf_operator
                 nanshe_windows_extension_host)
if(MSVC)
    target_compile_options(nanshe_windows_extension_tests PRIVATE /W4 /WX /utf-8)
endif()
add_custom_command(TARGET nanshe_windows_extension_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:nanshe_windows_pdf_worker>"
        "$<TARGET_FILE_DIR:nanshe_windows_extension_tests>/nanshe_windows_pdf_worker.exe")
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
    add_custom_command(TARGET nanshe_windows_extension_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
            "$<TARGET_FILE_DIR:nanshe_windows_extension_tests>/icudtl.dat")
endif()
if(NANSHE_ENABLE_PDFIUM AND EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
    add_custom_command(TARGET nanshe_windows_extension_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${NANSHE_PDFIUM_ROOT}/bin"
            "$<TARGET_FILE_DIR:nanshe_windows_extension_tests>")
endif()

set(_ext_closed_cases
    ext_help
    ext_list
    ext_notes_roundtrip
    ext_disable_refuse
    ext_status
    ext_pdf_held)
foreach(_case IN LISTS _ext_closed_cases)
    add_test(NAME "nanshe.win_research.pdfium_${_case}"
             COMMAND nanshe_windows_extension_tests "${_case}")
endforeach()

add_executable(nanshe_windows_real_pdf_tests RealPdfTests.cpp)
target_include_directories(nanshe_windows_real_pdf_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${NANSHE_ROOT}/src")
target_compile_definitions(nanshe_windows_real_pdf_tests PRIVATE
    "NANSHE_WIN_RESEARCH_FIXTURES=\"${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures\""
    WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(nanshe_windows_real_pdf_tests PRIVATE nanshe_windows_research)
add_dependencies(nanshe_windows_real_pdf_tests nanshe_windows_pdf_worker)
if(MSVC)
    target_compile_options(nanshe_windows_real_pdf_tests PRIVATE /W4 /WX /utf-8)
endif()

set(_pdfium_closed_cases
    default_off_held
    helper_truncated_held
    helper_malformed_held
    fixture_identity
    approval_before_inprocess
    inprocess_cancel_retire
    hash_mismatch
    scan_hold
    sandbox_unavailable
    package_missing_held
    path_escape_token
    consume_refuses_held
    stale_approval
    concurrent_busy
    idempotent_replay
    consume_cancel
    path_alias_token
    fake_crash_typed
    batch_two_docs
    batch_duplicate
    batch_partial
    duplicate_packet
    stale_packet
    ack_cancel
    batch_backpressure
    batch_status
    batch_cancel_queue
    ack_replay
    ack_out_of_order
    batch_restart
    concurrent_batches
    batch_retry
    shutdown_cancel
    journal_reconcile
    journal_corrupt
    journal_uncheckpointed
    journal_replay
    queue_fairness
    queue_backpressure
    cancel_admission
    journal_exhaust
    untrusted_inert
    untrusted_action
    untrusted_policy
    journal_reorder
    journal_duplicate_receipt
    journal_stale_checkpoint
    journal_truncated_tail
    catalog_multibatch
    catalog_duplicate
    ack_interrupt
    queue_starvation
    cancel_ack_boundary
    provenance_bind
    document_citation
    incomplete_citation
    journal_torn
    catalog_rebuild
    catalog_cross_replay
    ack_double
    cancel_receipt_boundary
    concurrent_restart)
if(NOT NANSHE_ENABLE_PDFIUM)
    list(APPEND _pdfium_closed_cases
        opt_in_unlinked_held
        extract_unlinked_held
        inprocess_unlinked_held)
endif()
foreach(_case IN LISTS _pdfium_closed_cases)
    add_test(NAME "nanshe.win_research.pdfium_${_case}"
             COMMAND nanshe_windows_real_pdf_tests "${_case}")
endforeach()

if(NANSHE_ENABLE_PDFIUM)
    if(EXISTS "${NANSHE_PDFIUM_ROOT}/icudtl.dat")
        add_custom_command(TARGET nanshe_windows_real_pdf_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${NANSHE_PDFIUM_ROOT}/icudtl.dat"
                "$<TARGET_FILE_DIR:nanshe_windows_real_pdf_tests>/icudtl.dat")
    endif()
    if(EXISTS "${NANSHE_PDFIUM_ROOT}/bin/pdfium.dll")
        add_custom_command(TARGET nanshe_windows_real_pdf_tests POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${NANSHE_PDFIUM_ROOT}/bin"
                "$<TARGET_FILE_DIR:nanshe_windows_real_pdf_tests>")
    endif()
    set(_pdfium_real_cases
        real_good_text
        real_malformed
        real_truncated
        real_over_pages
        real_image_only
        real_no_authority
        real_helper_good_text
        real_broker_good_text
        real_broker_cancel
        real_oversize
        real_package_hash
        real_sdp1_handoff
        real_process_good_text
        real_process_timeout
        real_js_inert
        real_text_budget
        real_broker_malformed
        real_consume_chunks
        real_image_only_outcome
        real_truncated_outcome
        real_dll_tamper
        real_process_crash
        real_e2e_consumer
        real_batch_e2e
        real_batch_mixed
        real_restart_after_crash
        real_hang_recovery
        real_batch_status
        real_batch_restart
        real_concurrent_batches
        real_journal_restart
        real_journal_corrupt
        real_queue_contention
        real_untrusted_authority
        real_untrusted_hostile
        real_multibatch_journal
        real_ack_restart
        real_checkpoint_crash
        real_forged_tool
        real_forged_url
        real_forged_developer
        real_mixed_hostile
        real_catalog_rebuild
        real_cancel_receipt)
    foreach(_case IN LISTS _pdfium_real_cases)
        add_test(NAME "nanshe.win_research.pdfium_${_case}"
                 COMMAND nanshe_windows_real_pdf_tests "${_case}")
        set_tests_properties("nanshe.win_research.pdfium_${_case}" PROPERTIES
            ENVIRONMENT "NANSHE_WIN_RESEARCH_PDF_EXTRACT=1")
    endforeach()
    add_test(NAME "nanshe.win_research.pdfium_real_operator_demo"
             COMMAND nanshe_windows_pdf_operator_tests real_operator_demo)
    set_tests_properties("nanshe.win_research.pdfium_real_operator_demo" PROPERTIES
        ENVIRONMENT "NANSHE_WIN_RESEARCH_PDF_EXTRACT=1")
    add_test(NAME "nanshe.win_research.pdfium_real_ext_demo"
             COMMAND nanshe_windows_extension_tests real_ext_demo)
    set_tests_properties("nanshe.win_research.pdfium_real_ext_demo" PROPERTIES
        ENVIRONMENT "NANSHE_WIN_RESEARCH_PDF_EXTRACT=1")
endif()
