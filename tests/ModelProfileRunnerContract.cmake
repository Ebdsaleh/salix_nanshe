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
# The saved-config path MUST leave the parenthesised IF before invoking
# Python, otherwise CMD eagerly expands %ERRORLEVEL% to a stale zero and
# the run archive can falsely claim PASS after an actual RED.
string(FIND "${runner}" "\n:model_accept_saved\n" saved_label)
string(FIND "${runner}" "\n:model_accept_bad_args\n" bad_args_label)
string(FIND "${runner}" "goto :model_accept_saved" saved_dispatch)
if(saved_label LESS core_label OR bad_args_label LESS saved_label OR
   saved_dispatch LESS core_label OR saved_dispatch GREATER saved_label)
    message(FATAL_ERROR "Saved GGUF acceptance not separated from IF command block")
endif()
math(EXPR saved_length "${bad_args_label} - ${saved_label}")
string(SUBSTRING "${runner}" ${saved_label} ${saved_length} saved_block)
string(FIND "${saved_block}"
    "py -3 \"%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py\" accept\n exit /b %ERRORLEVEL%"
    saved_python_exit)
if(saved_python_exit LESS 0)
    message(FATAL_ERROR "Native RED exit not propagated outside CMD IF block")
endif()
# Disallow the cmd /s quoting mode which turned the BAT path into
# a literal quoted command and failed before the CUDA build.
string(FIND "${python}" "\"cmd.exe\", \"/d\", \"/c\", \"call\"" safe_argv)
string(FIND "${python}" "\"cmd.exe\", \"/d\", \"/s\"" unsafe_argv)
if(safe_argv LESS 0 OR NOT unsafe_argv EQUAL -1)
    message(FATAL_ERROR "CUDA child batch invocation has unsafe CMD quoting")
endif()
string(FIND "${runner}" "FULL_GRANITE_GGUF_PATH" old_placeholder)
if(NOT old_placeholder EQUAL -1)
    message(FATAL_ERROR "Do not ship placeholder acceptance runner examples")
endif()
message(STATUS "PASS: saved/explicit private GGUF CMD dispatch, legacy set-model and original evidence lifecycle")
