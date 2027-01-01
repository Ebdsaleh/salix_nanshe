cmake_minimum_required(VERSION 3.21)
# NANSHE-INTERRUPTIBLE-INFERENCE-M01: request-scoped cancellation on the real llama.cpp runtime
# with SYNTHETIC weights (generated Granite-format GGUF; not a real model). Generates the model,
# then runs nanshe_synthetic_cancellation_test against it.
foreach(v NANSHE_TEST NANSHE_PYTHON NANSHE_VENDOR NANSHE_GENERATOR NANSHE_WORK)
  if(NOT DEFINED ${v})
    message(FATAL_ERROR "missing ${v}")
  endif()
endforeach()
set(work "${NANSHE_WORK}/synthetic_cancellation")
file(MAKE_DIRECTORY "${work}")
set(model "${work}/synthetic-granite-3.3.gguf")
# --cycle: the model never emits end-of-text, so generation runs until it is stopped.
execute_process(COMMAND "${NANSHE_PYTHON}" "${NANSHE_GENERATOR}" "${NANSHE_VENDOR}" "${model}" --cycle
                RESULT_VARIABLE gen OUTPUT_VARIABLE gen_out ERROR_VARIABLE gen_err)
if(NOT gen EQUAL 0)
  message(FATAL_ERROR "synthetic GGUF generation failed: ${gen_out}${gen_err}")
endif()
execute_process(COMMAND "${NANSHE_TEST}" "${model}" RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 240)
message("${out}${err}")
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "synthetic-weights cancellation test failed (${rc})")
endif()
