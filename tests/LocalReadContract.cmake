cmake_minimum_required(VERSION 3.21)
# Real Windows read-only executable with synthetic fixture paths.
if(NOT DEFINED NANSHE_READER OR NOT EXISTS "${NANSHE_READER}" OR
   NOT DEFINED NANSHE_TEST_ROOT OR NOT IS_DIRECTORY "${NANSHE_TEST_ROOT}")
  message(FATAL_ERROR "Missing reader executable or fixture root")
endif()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(root "${NANSHE_TEST_ROOT}/nanshe_read_${nonce}/Allowed Root")
set(sibling "${NANSHE_TEST_ROOT}/nanshe_read_${nonce}/Allowed Root-sibling")
file(MAKE_DIRECTORY "${root}/sub folder" "${sibling}")
file(WRITE "${root}/sample.txt" "first line\nsecond line\n")
file(WRITE "${root}/sub folder/cpp.txt" "std::vector<int> preserves C++\n")
file(WRITE "${sibling}/private.txt" "SIBLING DATA MUST NOT LEAK\n")
string(REPEAT "x" 65537 oversized)
file(WRITE "${root}/too-large.txt" "${oversized}")
string(ASCII 27 escape)
file(WRITE "${root}/escape.txt" "unsafe${escape}[31m\n")

function(expect_read label root_arg relative_arg success marker)
  execute_process(COMMAND "${NANSHE_READER}" "${root_arg}" "${relative_arg}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 10)
  if(success)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "${label}: expected success; rc=${rc}; ${error}")
    endif()
    string(FIND "${output}" "${marker}" match)
    if(match EQUAL -1)
      message(FATAL_ERROR "${label}: missing expected source-line output")
    endif()
  else()
    if(rc EQUAL 0)
      message(FATAL_ERROR "${label}: unsafe read admitted: ${output}")
    endif()
    string(FIND "${output}" "SIBLING DATA MUST NOT LEAK" leaked)
    if(NOT leaked EQUAL -1)
      message(FATAL_ERROR "${label}: outside content leaked")
    endif()
  endif()
endfunction()

expect_read(normal "${root}" "sample.txt" TRUE "LINE 1: first line")
expect_read(nested "${root}" "sub folder/cpp.txt" TRUE "std::vector<int>")
expect_read(traversal "${root}" "../Allowed Root-sibling/private.txt" FALSE "")
expect_read(backslash_traversal "${root}" "..\\Allowed Root-sibling\\private.txt" FALSE "")
expect_read(sibling_prefix "${root}" "sub folder/../../Allowed Root-sibling/private.txt" FALSE "")
expect_read(drive_absolute "${root}" "C:\\Windows\\win.ini" FALSE "")
expect_read(ads "${root}" "sample.txt:stream" FALSE "")
expect_read(terminal_control "${root}" "escape.txt" FALSE "")
expect_read(byte_cap "${root}" "too-large.txt" FALSE "")

# Optional symlink fixture: report SKIPPED if OS policy denies creation.
file(CREATE_LINK "${sibling}/private.txt" "${root}/jump.txt"
    SYMBOLIC RESULT symlink_result)
if(symlink_result STREQUAL "0")
  expect_read(symlink_escape "${root}" "jump.txt" FALSE "")
else()
  message(STATUS "Symlink negative fixture SKIPPED: ${symlink_result}")
endif()

# Explicit FIND uses the same handle-confirmed file within the same root.
function(expect_find label root_arg relative_arg pattern allowed marker)
  execute_process(COMMAND "${NANSHE_READER}" --find
    "${root_arg}" "${relative_arg}" "${pattern}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 10)
  if(allowed)
    if(NOT rc EQUAL 0)
      message(FATAL_ERROR "${label}: allowed FIND rejected (rc=${rc}): ${error}")
    endif()
    string(FIND "${output}" "${marker}" match)
    if(match EQUAL -1)
      message(FATAL_ERROR "${label}: expected line citation/match missing")
    endif()
  else()
    if(rc EQUAL 0)
      message(FATAL_ERROR "${label}: prohibited FIND was admitted: ${output}")
    endif()
    string(FIND "${output}" "SIBLING DATA MUST NOT LEAK" leak)
    if(NOT leak EQUAL -1)
      message(FATAL_ERROR "${label}: outside content leaked")
    endif()
  endif()
endfunction()

expect_find(first_match "${root}" "sample.txt" "second" TRUE "LINE 2: second line")
expect_find(cpp_match "${root}" "sub folder/cpp.txt"
            "std::vector<int>" TRUE "LINE 1: std::vector<int>")
expect_find(no_match "${root}" "sample.txt" "NoSuchTerm" TRUE "MATCHES shown=0")
expect_find(traversal_denied "${root}" "../Allowed Root-sibling/private.txt"
            "SIBLING" FALSE "")
expect_find(control_query_denied "${root}" "sample.txt" "bad${escape}" FALSE "")
string(REPEAT "skip\n" 84 prior_lines)
file(WRITE "${root}/later.txt" "${prior_lines}needle on line 85\n")
expect_find(after_excerpt_limit "${root}" "later.txt" "needle"
            TRUE "LINE 85: needle on line 85")
string(REPEAT "needle\n" 22 many_matches)
file(WRITE "${root}/twenty-two.txt" "${many_matches}")
expect_find(match_count_cap "${root}" "twenty-two.txt" "needle"
            TRUE "[TRUNCATED after 20 matching lines]")
string(REPEAT "x" 239 ascii_prefix)
file(WRITE "${root}/utf8-boundary.txt" "${ascii_prefix}é suffix\n")
expect_read(utf8_cut_safe "${root}" "utf8-boundary.txt" TRUE "[TRUNCATED]")


# Regression: two long matching README lines previously exceeded the
# 700-byte source budget in an actual resident-model chat session.
string(REPEAT "A" 360 long_a)
string(REPEAT "B" 360 long_b)
file(WRITE "${root}/grounding-long.txt"
    "Granite 3.3 2B Q4_K_M ${long_a}\n"
    "Granite is referenced again ${long_b}\n"
    "No matching keyword here\n")

# Source-backed reasoning requires nearby implementation, not only the
# symbol declaration. Test real HANDLE-based excerpt with numbered context.
file(WRITE "${root}/constructor.cpp"
    "InferenceWorker::InferenceWorker(std::unique_ptr<IEngine> engine,\n"
    " std::size_t max_pending)\n"
    "  : queue_(max_pending), engine_(std::move(engine)) {\n"
    "  worker_ = std::thread([this] { run(); });\n"
    "}\n")
execute_process(
  COMMAND "${NANSHE_READER}" --test-grounded-evidence
          "${root}" "constructor.cpp" "InferenceWorker::InferenceWorker"
  RESULT_VARIABLE context_rc
  OUTPUT_VARIABLE context_out
  ERROR_VARIABLE context_err
  TIMEOUT 10)
if(NOT context_rc EQUAL 0)
  message(FATAL_ERROR "Source-context read rejected: ${context_rc}; ${context_err}")
endif()
foreach(marker IN ITEMS
    "LINE 1: InferenceWorker::InferenceWorker"
    "LINE 2:  std::size_t max_pending"
    "LINE 3:   : queue_(max_pending)"
    "LINE 4:   worker_ = std::thread")
  string(FIND "${context_out}" "${marker}" at)
  if(at EQUAL -1)
    message(FATAL_ERROR "Actual source context missing citation: ${marker}")
  endif()
endforeach()
string(LENGTH "${context_out}" context_out_bytes)
if(context_out_bytes GREATER 750)
  message(FATAL_ERROR "Contextual source exceeded the model evidence budget")
endif()

execute_process(
  COMMAND "${NANSHE_READER}" --test-grounded-evidence
          "${root}" "grounding-long.txt" "Granite"
  RESULT_VARIABLE ground_rc
  OUTPUT_VARIABLE ground_out
  ERROR_VARIABLE ground_err
  TIMEOUT 10)
if(NOT ground_rc EQUAL 0)
  message(FATAL_ERROR "grounded READ cap regression rejected real long lines: ${ground_rc}; ${ground_err}")
endif()
string(FIND "${ground_out}" "LINE 1: Granite 3.3 2B Q4_K_M" first_match)
string(FIND "${ground_out}" "LINE 2: Granite is referenced again" second_match)
if(first_match EQUAL -1 OR second_match EQUAL -1)
  message(FATAL_ERROR "grounding truncated away source name/line references")
endif()
string(LENGTH "${ground_out}" ground_bytes)
if(ground_bytes GREATER 750)
  message(FATAL_ERROR "grounded READ evidence oversized despite safe cap")
endif()
execute_process(
  COMMAND "${NANSHE_READER}" --test-grounded-evidence
          "${root}" "../Allowed Root-sibling/private.txt" "SIBLING"
  RESULT_VARIABLE escaped_rc OUTPUT_VARIABLE escaped_out TIMEOUT 10)
if(escaped_rc EQUAL 0 OR NOT escaped_out STREQUAL "")
  message(FATAL_ERROR "grounding regression path escape was admitted")
endif()

file(REMOVE_RECURSE "${NANSHE_TEST_ROOT}/nanshe_read_${nonce}")
message(STATUS "Nanshe explicit-root read-only contract PASS")
