cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_MODEL_PIPE OR NOT EXISTS "${NANSHE_MODEL_PIPE}" OR
   NOT DEFINED NANSHE_TEST_ROOT OR NOT IS_DIRECTORY "${NANSHE_TEST_ROOT}")
    message(FATAL_ERROR "Native model pipe EXE/test root absent")
endif()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(tmp "${NANSHE_TEST_ROOT}/nanshe_pipe_router_${nonce}")
set(root "${tmp}/Allowed Root")
file(MAKE_DIRECTORY "${root}/src/core" "${tmp}/outside")
file(WRITE "${root}/README.md" "Granite 3.3 2B is the selected model.\n")
file(WRITE "${root}/src/core/InferenceWorker.cpp"
    "InferenceWorker::InferenceWorker(std::unique_ptr<IEngine> engine,\n"
    " std::size_t pending)\n"
    " : queue_(pending), engine_(std::move(engine)) { }\n")
file(WRITE "${tmp}/outside/private.txt" "SECRET OUTSIDE\n")
execute_process(
  COMMAND "${NANSHE_MODEL_PIPE}" --self-test-router "${root}"
  RESULT_VARIABLE status OUTPUT_VARIABLE result ERROR_VARIABLE error
  TIMEOUT 15)
if(NOT status EQUAL 0 OR
   NOT result MATCHES "PASS: actual rooted READ/repo/where routing")
  message(FATAL_ERROR "Native model pipe read-only router failed: ${status}; ${result}; ${error}")
endif()
file(REMOVE_RECURSE "${tmp}")
message(STATUS "Nanshe real Windows model pipe routing contract PASS")
