cmake_minimum_required(VERSION 3.21)
# Produces only an identifier on stdout for cmd.exe FOR /F.
string(TIMESTAMP now "%Y%m%d-%H%M%S")
string(RANDOM LENGTH 8 ALPHABET "0123456789abcdef" nonce)
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "NANSHE-${now}-${nonce}"
  RESULT_VARIABLE result)
if(NOT result EQUAL 0)
  message(FATAL_ERROR "Could not generate Nanshe run identifier")
endif()
