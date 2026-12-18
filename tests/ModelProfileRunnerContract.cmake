cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_SOURCE_DIR)
    message(FATAL_ERROR "Nanshe source directory required")
endif()
file(READ "${NANSHE_SOURCE_DIR}/scripts/windows/nanshe.bat" runner)
file(READ "${NANSHE_SOURCE_DIR}/scripts/windows/nanshe_model_profiles.py" python)
string(REPLACE "\r\n" "\n" runner "${runner}")
string(FIND "${runner}" "\n:help\n" help_label)
string(FIND "${runner}" "\n:model_cuda_accept\n" accept_label)
string(FIND "${runner}" "\n:model_cuda_accept_core\n" core_label)
string(FIND "${runner}" "\n:set_model\n" legacy_label)
if(help_label LESS 0 OR accept_label LESS 0 OR
   core_label LESS accept_label OR legacy_label LESS accept_label)
    message(FATAL_ERROR "Critical existing or CUDA acceptance label missing")
endif()
foreach(pair IN ITEMS
  "set-granite|set_granite"
  "set-qwen4|set_qwen4"
  "models-status|models_status"
  "models-preflight|models_preflight"
  "import-vccc-models|import_vccc_models"
  "import-legacy-granite|import_legacy_granite"
  "import-legacy-qwen4|import_legacy_qwen4")
    string(REPLACE "|" ";" fields "${pair}")
    list(GET fields 0 command)
    list(GET fields 1 label)
    set(route "if /I \"%NANSHE_ACTION%\"==\"${command}\" goto :${label}")
    string(FIND "${runner}" "${route}" entry)
    string(FIND "${runner}" "\n:${label}\n" implementation)
    string(FIND "${runner}" "\n:${label}\n" final REVERSE)
    if(entry LESS 0 OR entry GREATER help_label OR
       implementation LESS accept_label OR NOT implementation EQUAL final)
        message(FATAL_ERROR "Private model command dispatch damaged: ${command}")
    endif()
endforeach()
foreach(required IN ITEMS
   "call :begin_evidence"
   "nanshe_model_profiles.py\" accept"
   "accept --granite"
   "accept --granite \"%~1\" --qwen4 \"%~2\" --root \"%~3\" --layers \"%~4\""
   "call :publish_evidence"
   "NANSHE_RUN_RC=%ERRORLEVEL%"
   "\n:set_model\n"
   "active_model.txt")
    string(FIND "${runner}" "${required}" present)
    if(present LESS 0)
        message(FATAL_ERROR "Private acceptance/evidence/legacy contract missing: ${required}")
    endif()
endforeach()
foreach(required IN ITEMS
    "def preflight("
    "def import_vccc("
    "def import_legacy("
    "def run_accept("
    "def verify_model("
    "model-cuda-full"
    "model-full"
    "cuda-cpu-fallback"
    "nanshe_cuda_smoke.py")
    string(FIND "${python}" "${required}" present)
    if(present LESS 0)
        message(FATAL_ERROR "Profile tool contract missing: ${required}")
    endif()
endforeach()
string(FIND "${runner}" "FULL_GRANITE_GGUF_PATH" old_placeholder)
if(NOT old_placeholder EQUAL -1)
    message(FATAL_ERROR "Do not ship placeholder acceptance runner examples")
endif()
message(STATUS "PASS: saved/explicit private GGUF CMD dispatch, legacy set-model and original evidence lifecycle")
