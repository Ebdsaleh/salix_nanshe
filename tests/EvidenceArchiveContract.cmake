cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_SOURCE_DIR)
  message(FATAL_ERROR "NANSHE_SOURCE_DIR not defined")
endif()
set(sut "${NANSHE_SOURCE_DIR}/scripts/windows/package_evidence.cmake")
set(run_generator "${NANSHE_SOURCE_DIR}/scripts/windows/new_run_id.cmake")
set(legacy_sut "${NANSHE_SOURCE_DIR}/scripts/windows/organize_legacy.cmake")
foreach(path IN ITEMS "${sut}" "${run_generator}" "${legacy_sut}")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Evidence contract dependency missing: ${path}")
  endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${run_generator}"
  OUTPUT_VARIABLE id_out RESULT_VARIABLE id_rc ERROR_VARIABLE id_err)
string(STRIP "${id_out}" id_out)
string(LENGTH "${id_out}" id_len)
if(NOT id_rc EQUAL 0 OR NOT id_len EQUAL 31 OR
   NOT id_out MATCHES "^NANSHE-[0-9]+-[0-9]+-[0-9a-f]+$")
  message(FATAL_ERROR "Run ID generation failed: ${id_out}; ${id_err}")
endif()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef suffix)
set(test_root "${CMAKE_CURRENT_BINARY_DIR}/nanshe_evidence_contract_${suffix}")
set(log_root "${test_root}/Logs With Spaces")
set(run_root "${log_root}/runs")
set(desktop "${test_root}/Desktop With Spaces")
set(checkout "${test_root}/Sample Git Checkout")
file(MAKE_DIRECTORY "${run_root}" "${desktop}" "${checkout}")
find_program(git NAMES git git.exe REQUIRED)
execute_process(COMMAND "${git}" init -q "${checkout}" RESULT_VARIABLE git_rc)
if(NOT git_rc EQUAL 0)
  message(FATAL_ERROR "Unable to construct Git test fixture")
endif()
execute_process(COMMAND "${git}" -C "${checkout}" -c user.name=fixture
  -c user.email=fixture@example.invalid commit --allow-empty -q -m evidence-fixture
  RESULT_VARIABLE commit_rc ERROR_VARIABLE commit_error)
if(NOT commit_rc EQUAL 0)
  message(FATAL_ERROR "Cannot commit fixture: ${commit_error}")
endif()
set(first "NANSHE-20261216-125400-abc12345")
file(MAKE_DIRECTORY "${run_root}/${first}")
file(WRITE "${run_root}/${first}/console_output.txt" "first run: RED build\n")
file(WRITE "${run_root}/${first}/diagnostics.txt" "build exited 1\n")
# The binary opt-in checkpoint must be included in the immutable ZIP and
# checksums.sha256, even when the overall run is RED.
file(WRITE "${run_root}/${first}/synthetic.nshc" "NSHC1 synthetic fixture (no user data)\n")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=${first}"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=FAIL" "-DNANSHE_EXIT_CODE=1" -P "${sut}"
  RESULT_VARIABLE first_rc OUTPUT_VARIABLE first_out ERROR_VARIABLE first_error)
if(NOT first_rc EQUAL 0)
  message(FATAL_ERROR "Failed-run archive was not produced: ${first_out} ${first_error}")
endif()
set(first_archive "${log_root}/archives/Nanshe_Evidence_${first}.zip")
file(SHA256 "${run_root}/${first}/synthetic.nshc" expected_checkpoint_sha)
file(READ "${run_root}/${first}/checksums.sha256" first_hashes)
string(FIND "${first_hashes}"
  "${expected_checkpoint_sha}  synthetic.nshc\n" checkpoint_hash_index)
if(checkpoint_hash_index EQUAL -1)
  message(FATAL_ERROR "Binary checkpoint missing from archive checksum ledger")
endif()
file(READ "${run_root}/${first}/manifest.txt" first_manifest)
if(NOT first_manifest MATCHES "checkpoint_count=1")
  message(FATAL_ERROR "Binary checkpoint count not declared in manifest")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${first_archive}"
  RESULT_VARIABLE checkpoint_list_rc OUTPUT_VARIABLE checkpoint_members)
string(FIND "${checkpoint_members}" "${first}/synthetic.nshc" checkpoint_archive_index)
if(NOT checkpoint_list_rc EQUAL 0 OR checkpoint_archive_index EQUAL -1)
  message(FATAL_ERROR "Binary checkpoint missing from immutable evidence ZIP")
endif()
file(SHA256 "${first_archive}" first_sha)
set(second "NANSHE-20261216-125401-abc12345")
file(MAKE_DIRECTORY "${run_root}/${second}")
file(WRITE "${run_root}/${second}/console_output.txt" "second run: 92/92 GREEN\n")
file(WRITE "${run_root}/${second}/ctest-discovery.txt" "Total Tests: 92\n")
file(WRITE "${run_root}/${second}/ctest.txt" "100% tests passed, 0 failed of 92\n")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=${second}"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=PASS" "-DNANSHE_EXIT_CODE=0" -P "${sut}"
  RESULT_VARIABLE second_rc OUTPUT_VARIABLE second_out ERROR_VARIABLE second_error)
if(NOT second_rc EQUAL 0)
  message(FATAL_ERROR "Second run archive failed: ${second_out} ${second_error}")
endif()
file(SHA256 "${first_archive}" old_sha)
if(NOT old_sha STREQUAL first_sha)
  message(FATAL_ERROR "Previous immutable run ZIP was modified")
endif()
file(SHA256 "${desktop}/Nanshe_Evidence.zip" desktop_sha)
file(SHA256 "${log_root}/archives/Nanshe_Evidence_${second}.zip" new_sha)
if(NOT desktop_sha STREQUAL new_sha)
  message(FATAL_ERROR "Stable Desktop archive does not match latest immutable ZIP")
endif()
# Every Desktop upload pair is immutable, identified by the same run ID.
set(first_desktop_zip "${desktop}/Nanshe_Evidence_${first}.zip")
set(second_desktop_zip "${desktop}/Nanshe_Evidence_${second}.zip")
set(first_desktop_log "${desktop}/console_output_${first}.txt")
set(second_desktop_log "${desktop}/console_output_${second}.txt")
foreach(path IN ITEMS "${first_desktop_zip}" "${second_desktop_zip}"
                      "${first_desktop_log}" "${second_desktop_log}")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing immutable Desktop upload artifact: ${path}")
  endif()
endforeach()
file(SHA256 "${first_desktop_zip}" first_desktop_sha)
file(SHA256 "${second_desktop_zip}" second_desktop_sha)
if(NOT first_desktop_sha STREQUAL first_sha OR
   NOT second_desktop_sha STREQUAL new_sha)
  message(FATAL_ERROR "Immutable Desktop ZIP does not match original archive")
endif()
file(READ "${first_desktop_log}" first_desktop_text)
file(READ "${second_desktop_log}" second_desktop_text)
if(NOT first_desktop_text STREQUAL "first run: RED build\n" OR
   NOT second_desktop_text STREQUAL "second run: 92/92 GREEN\n")
  message(FATAL_ERROR "Immutable Desktop logs differ from raw original")
endif()
file(READ "${first_desktop_zip}.sha256" first_desktop_check)
file(READ "${second_desktop_zip}.sha256" second_desktop_check)
if(NOT first_desktop_check STREQUAL "${first_sha}  Nanshe_Evidence_${first}.zip\n" OR
   NOT second_desktop_check STREQUAL "${new_sha}  Nanshe_Evidence_${second}.zip\n")
  message(FATAL_ERROR "Immutable Desktop checksum companion mismatch")
endif()
file(READ "${desktop}/Nanshe_Evidence.zip.sha256" checksum)
if(NOT checksum STREQUAL "${desktop_sha}  Nanshe_Evidence.zip\n")
  message(FATAL_ERROR "Stable ZIP checksum is incorrect")
endif()
file(READ "${desktop}/console_output.txt" console)
if(NOT console STREQUAL "second run: 92/92 GREEN\n")
  message(FATAL_ERROR "Stable console transcript does not match latest run")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${desktop}/Nanshe_Evidence.zip"
  RESULT_VARIABLE list_rc OUTPUT_VARIABLE members)
if(NOT list_rc EQUAL 0)
  message(FATAL_ERROR "Cannot list valid ZIP")
endif()
foreach(entry IN ITEMS "console_output.txt" "manifest.txt" "checksums.sha256"
                       "ctest-discovery.txt" "ctest.txt")
  string(FIND "${members}" "${second}/${entry}" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "Archive missing ${entry}")
  endif()
endforeach()
file(READ "${run_root}/${first}/console_output.txt" original)
if(NOT original STREQUAL "first run: RED build\n")
  message(FATAL_ERROR "Raw old console output changed")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=../../escape"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=PASS" "-DNANSHE_EXIT_CODE=0" -P "${sut}"
  RESULT_VARIABLE traversal_rc OUTPUT_QUIET ERROR_QUIET)
if(traversal_rc EQUAL 0)
  message(FATAL_ERROR "Traversal run ID was accepted")
endif()
set(empty "NANSHE-20261216-125402-abc12345")
file(MAKE_DIRECTORY "${run_root}/${empty}")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=${empty}"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=PASS" "-DNANSHE_EXIT_CODE=0" -P "${sut}"
  RESULT_VARIABLE empty_rc OUTPUT_QUIET ERROR_QUIET)
if(empty_rc EQUAL 0)
  message(FATAL_ERROR "Empty run evidence was incorrectly archived")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=${second}"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=PASS" "-DNANSHE_EXIT_CODE=0" -P "${sut}"
  RESULT_VARIABLE repeat_rc OUTPUT_QUIET ERROR_QUIET)
if(repeat_rc EQUAL 0)
  message(FATAL_ERROR "An existing immutable run archive was overwritten")
endif()
# Legacy files are not moved unless and until the ZIP is verified.
file(WRITE "${log_root}/nanshe-ctest-1-2.txt" "prior raw result\n")
file(WRITE "${log_root}/nanshe-ctest-discovery-1-2.txt" "prior discovery\n")
set(legacy "NANSHE-20261216-125403-abc12345")
file(MAKE_DIRECTORY "${run_root}/${legacy}")
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_LOG_DIR=${log_root}" "-DNANSHE_RUN_ID=${legacy}"
  "-DNANSHE_LEGACY_STAGE=PREPARE" -P "${legacy_sut}"
  RESULT_VARIABLE stage_rc OUTPUT_VARIABLE stage_out ERROR_VARIABLE stage_error)
if(NOT stage_rc EQUAL 0 OR NOT EXISTS "${log_root}/nanshe-ctest-1-2.txt")
  message(FATAL_ERROR "Legacy staging moved the source early: ${stage_out} ${stage_error}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_EVIDENCE_ROOT=${run_root}" "-DNANSHE_RUN_ID=${legacy}"
  "-DNANSHE_ARCHIVE_DIR=${desktop}" "-DNANSHE_SOURCE_ROOT=${checkout}"
  "-DNANSHE_OUTCOME=MANUAL" "-DNANSHE_EXIT_CODE=0" -P "${sut}"
  RESULT_VARIABLE legacy_rc OUTPUT_VARIABLE legacy_out ERROR_VARIABLE legacy_error)
if(NOT legacy_rc EQUAL 0)
  message(FATAL_ERROR "Legacy ZIP failed: ${legacy_out} ${legacy_error}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}"
  "-DNANSHE_LOG_DIR=${log_root}" "-DNANSHE_RUN_ID=${legacy}"
  "-DNANSHE_LEGACY_STAGE=FINALIZE" -P "${legacy_sut}"
  RESULT_VARIABLE move_rc OUTPUT_VARIABLE move_out ERROR_VARIABLE move_error)
if(NOT move_rc EQUAL 0 OR EXISTS "${log_root}/nanshe-ctest-1-2.txt" OR
   NOT EXISTS "${log_root}/legacy/${legacy}/nanshe-ctest-1-2.txt")
  message(FATAL_ERROR "Legacy move after verified ZIP failed: ${move_out} ${move_error}")
endif()
file(REMOVE_RECURSE "${test_root}")
message(STATUS "Nanshe evidence contract PASS: archive, stable pair, immutable runs, checksums, negative IDs, legacy migration")
