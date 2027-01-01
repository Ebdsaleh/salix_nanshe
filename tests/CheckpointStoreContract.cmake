cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_CHECKPOINT_EXE OR
   NOT EXISTS "${NANSHE_CHECKPOINT_EXE}" OR
   NOT DEFINED NANSHE_TEST_ROOT OR
   NOT IS_DIRECTORY "${NANSHE_TEST_ROOT}")
  message(FATAL_ERROR "Missing checkpoint executable or test fixture root")
endif()
string(RANDOM LENGTH 8 ALPHABET 0123456789abcdef nonce)
set(root "${NANSHE_TEST_ROOT}/nanshe_checkpoints_${nonce}")
set(source "${root}/source")
set(private "${root}/private")
file(MAKE_DIRECTORY "${source}" "${private}")
execute_process(COMMAND "${NANSHE_CHECKPOINT_EXE}" "${source}" "${private}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error
    TIMEOUT 20)
if(NOT result EQUAL 0 OR NOT output MATCHES "PASS: private checkpoint")
  message(FATAL_ERROR "Checkpoint Windows IO contract RED: code=${result}; ${error}")
endif()
file(REMOVE_RECURSE "${root}")
message(STATUS "Nanshe checkpoint Windows IO contract PASS")
