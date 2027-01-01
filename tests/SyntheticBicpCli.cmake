cmake_minimum_required(VERSION 3.21)
# BICP first slice through the REAL operator CLI and REAL llama.cpp, with SYNTHETIC weights (not
# a real model; answer quality is meaningless here). Proves the stage seam end to end: separate
# isolated stage calls through the existing worker, typed per-stage outcomes, a recheck for the
# named cross-file relation, honest Completed vs Partial task outcomes, and admission refusals.
foreach(v NANSHE_CLI NANSHE_PYTHON NANSHE_VENDOR NANSHE_GENERATOR NANSHE_WORK)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "missing ${v}")
  endif()
endforeach()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(work "${NANSHE_WORK}/synthetic_bicp_${nonce}")
file(MAKE_DIRECTORY "${work}/src")
set(eog "${work}/synthetic-granite-3.3.gguf")
set(cycle "${work}/synthetic-granite-3.3-cycle.gguf")
execute_process(COMMAND "${NANSHE_PYTHON}" "${NANSHE_GENERATOR}" "${NANSHE_VENDOR}" "${eog}"
  RESULT_VARIABLE rc ERROR_VARIABLE err TIMEOUT 120)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "EOG fixture generation failed: ${rc} ${err}")
endif()
execute_process(COMMAND "${NANSHE_PYTHON}" "${NANSHE_GENERATOR}" "${NANSHE_VENDOR}" "${cycle}" --cycle
  RESULT_VARIABLE rc ERROR_VARIABLE err TIMEOUT 120)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "cycle fixture generation failed: ${rc} ${err}")
endif()
file(WRITE "${work}/src/math.cpp" "#include \"math.h\"\n// Adds two integers.\nint add(int a, int b) {\n    return a + b;\n}\n")
file(WRITE "${work}/src/main.cpp" "#include <cstdio>\n#include \"math.h\"\nint main() {\n    std::printf(\"%d\\n\", add(2, 3));\n    return 0;\n}\n")
set(doc "")
foreach(i RANGE 1 30)
  string(APPEND doc "## Section ${i}\n\n")
  foreach(k RANGE 0 8)
    if(i EQUAL 18 AND k EQUAL 4)
      string(APPEND doc "Paragraph line ${k} of section ${i} mentions the zebra crossing rules.\n")
    else()
      string(APPEND doc "Paragraph line ${k} of section ${i} talks about ordinary roads.\n")
    endif()
  endforeach()
  string(APPEND doc "\n")
endforeach()
file(WRITE "${work}/src/roads.md" "${doc}")
file(WRITE "${work}/outside.txt" "outside the root\n")

function(expect label text)
  foreach(e IN LISTS ARGN)
    string(FIND "${text}" "${e}" at)
    if(at EQUAL -1)
      message(FATAL_ERROR "${label} lacks '${e}':\n${text}")
    endif()
  endforeach()
endfunction()

# 1. Two-source C++ with a definition/use relation: 2 reading calls + 1 recheck + 1 synthesis.
execute_process(COMMAND "${NANSHE_CLI}" --model "${eog}" --profile granite --source-root "${work}/src"
    --source math.cpp --source main.cpp --staged-ask "What does main print, and how does add compute it?"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 240)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "two-source run: expected exit 0 (completed), got ${rc}\n${out}")
endif()
expect("two-source run" "${out}"
  "stage 1 observe S1 L1-L5 (math.cpp): outcome=completed stop=model-eog"
  "stage 2 observe S2 L1-L6 (main.cpp): outcome=completed"
  "stage 3 recheck `add` is defined at S1 L3 (math.cpp) and used at S2 L4 (main.cpp): outcome=completed"
  "stage 4 synthesize"
  "staged status: outcome=completed scope=covered units_read=2/2 calls=4 rechecks=1")

# 2. Long document, never-EOG weights: 5 of 8 segments read in separate calls, all stop on their
#    token budget, so the task is honestly Partial (exit 1), never Completed.
execute_process(COMMAND "${NANSHE_CLI}" --model "${cycle}" --profile granite --source-root "${work}/src"
    --source roads.md --staged-ask "What are the zebra crossing rules?"
  RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 240)
if(NOT rc EQUAL 1)
  message(FATAL_ERROR "long-document run: expected exit 1 (partial), got ${rc}\n${out}")
endif()
expect("long-document run" "${out}"
  "8 segment(s); 5 selected for separate reading calls, 3 not read"
  "stage 5 observe S1 L193-L240 (roads.md): outcome=partial stop=total-tokens"
  "stage 6 synthesize"
  "PARTIAL ANSWER"
  "(call budget)"
  "staged status: outcome=partial scope=incomplete units_read=0/8 calls=6")

# 3. Admission refusals (no model call happens for refused input).
file(WRITE "${work}/cmds.txt" "/add ../outside.txt\n/add nosuch.cpp\n/staged anything?\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --model "${eog}" --profile granite --source-root "${work}/src"
  INPUT_FILE "${work}/cmds.txt" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
expect("admission run" "${out}" "outside the source root" "file not found" "nothing to read")

# 4. The finished staged exchange enters the conversation once (follow-ups see it: the next chat
#    turn's prompt is longer than the same turn in a fresh session), and /show prints exact lines.
file(WRITE "${work}/follow.txt" "/add math.cpp\n/add main.cpp\n/staged What does main print?\nhello\n/show S1 L3-L4\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --model "${eog}" --profile granite --source-root "${work}/src"
  INPUT_FILE "${work}/follow.txt" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
expect("follow-up run" "${out}" "conversation: this question and a bounded excerpt of the answer were added as one exchange"
  "  L3| int add(int a, int b) {" "  L4|     return a + b;")
file(WRITE "${work}/fresh.txt" "hello\n/exit\n")
execute_process(COMMAND "${NANSHE_CLI}" --model "${eog}" --profile granite
  INPUT_FILE "${work}/fresh.txt" RESULT_VARIABLE rc OUTPUT_VARIABLE fresh ERROR_VARIABLE err TIMEOUT 120)
string(REGEX MATCH "status: outcome=completed[^\n]*intent=quick-chat[^\n]*prompt_tokens=([0-9]+)" m1 "${out}")
set(with_history "${CMAKE_MATCH_1}")
string(REGEX MATCH "status: outcome=completed[^\n]*prompt_tokens=([0-9]+)" m2 "${fresh}")
set(without_history "${CMAKE_MATCH_1}")
if(with_history STREQUAL "" OR without_history STREQUAL "" OR NOT with_history GREATER without_history)
  message(FATAL_ERROR "follow-up turn did not carry the staged exchange: ${with_history} vs ${without_history}\n${out}")
endif()
