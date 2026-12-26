cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_REPO_SEARCH OR NOT EXISTS "${NANSHE_REPO_SEARCH}" OR
   NOT DEFINED NANSHE_TEST_ROOT OR NOT IS_DIRECTORY "${NANSHE_TEST_ROOT}")
  message(FATAL_ERROR "Expected real repository search executable and test root")
endif()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(top "${NANSHE_TEST_ROOT}/nanshe_repo_search_${nonce}")
set(root "${top}/Allowed Root")
set(outside "${top}/Allowed Root-neighbour")
file(MAKE_DIRECTORY "${root}/src/core" "${root}/docs" "${root}/.git" "${outside}")
file(WRITE "${root}/README.md" "Project: Granite 3.3 local README\n")
file(WRITE "${root}/src/Engine.cpp" "#include <vector>\nclass NansheHarness {};\n")
# Deliberate trap: the documentation quotes the exact C++ signature but
# does NOT define it. Repository search must prefer the real source.
file(WRITE "${root}/docs/mentions.md"
    "InferenceWorker::InferenceWorker is defined in\n"
    "DOC_ONLY_REFERENCE appears only in this note.\n")
file(WRITE "${root}/src/core/InferenceWorker.cpp"
    "// Constructor implementation, not just docs\n"
    "InferenceWorker::InferenceWorker() {}\n")

# False-positive C++ comment in a filename sorting earlier than the true implementation.
file(WRITE "${root}/src/AAAReference.cpp"
    "// InferenceWorker::InferenceWorker is defined elsewhere\n")
file(WRITE "${root}/.git/private.txt" "SENTINEL_HIDDEN hidden repo metadata\n")
file(WRITE "${outside}/outside.md" "SENTINEL_OUTSIDE SHOULD NEVER LEAK\n")
function(expect_search label search_root query allowed marker)
  execute_process(COMMAND "${NANSHE_REPO_SEARCH}" "${search_root}" "${query}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 15)
  if(allowed)
    if(NOT status EQUAL 0)
      message(FATAL_ERROR "${label}: read failed rc=${status}; ${error}")
    endif()
    string(FIND "${output}" "${marker}" found)
    if(found EQUAL -1)
      message(FATAL_ERROR "${label}: missing expected file citation")
    endif()
  else()
    if(status EQUAL 0 OR NOT output STREQUAL "")
      message(FATAL_ERROR "${label}: rejected search leaked output or succeeded")
    endif()
  endif()
endfunction()
expect_search(readme_first "${root}" "Granite" TRUE "LINE 1: Project: Granite 3.3")
expect_search(nested_cpp "${root}" "NansheHarness" TRUE "LINE 2: class NansheHarness")
expect_search(definition_over_docs "${root}" "InferenceWorker::InferenceWorker"
              TRUE "NANSHE READ-ONLY SOURCE: src\\core\\InferenceWorker.cpp")
expect_search(definition_line "${root}" "InferenceWorker::InferenceWorker"
              TRUE "LINE 2: InferenceWorker::InferenceWorker()")
expect_search(document_fallback "${root}" "DOC_ONLY_REFERENCE"
              TRUE "NANSHE READ-ONLY SOURCE: docs\\mentions.md")

expect_search(not_found "${root}" "UNKNOWN_NEEDLE" FALSE "")
expect_search(git_ignored "${root}" "SENTINEL_HIDDEN" FALSE "")
expect_search(outside_ignored "${root}" "SENTINEL_OUTSIDE" FALSE "")
expect_search(invalid_query "${root}" "invalid\ncontrol" FALSE "")
file(CREATE_LINK "${outside}/outside.md" "${root}/src/jump.md"
    SYMBOLIC RESULT symlink_result)
if(symlink_result STREQUAL "0")
  expect_search(symlink_denied "${root}" "SENTINEL_OUTSIDE" FALSE "")
else()
  message(STATUS "Nanshe repo-search symlink negative SKIPPED (${symlink_result})")
endif()
file(REMOVE_RECURSE "${top}")
message(STATUS "Nanshe real Windows repository search contract PASS")
