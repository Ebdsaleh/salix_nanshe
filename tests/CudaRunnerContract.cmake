cmake_minimum_required(VERSION 3.21)
if(NOT DEFINED NANSHE_SOURCE_DIR)
    message(FATAL_ERROR "Nanshe source root absent")
endif()
file(READ "${NANSHE_SOURCE_DIR}/scripts/windows/nanshe.bat" runner)
file(READ "${NANSHE_SOURCE_DIR}/scripts/windows/prepare-nanshe.bat" prepare)
file(READ "${NANSHE_SOURCE_DIR}/scripts/windows/nanshe_model_profiles.py" profiles)
file(READ "${NANSHE_SOURCE_DIR}/CMakeLists.txt" project_cmake)
# Windows Git checkouts may use CRLF: normalise only the in-memory
# test input, never rewrite the tracked batch files.
string(REPLACE "\r\n" "\n" runner "${runner}")
string(REPLACE "\r\n" "\n" prepare "${prepare}")

string(FIND "${runner}" "\n:help\n" help_label)
string(FIND "${runner}" "\n:model_full\n" cpu_label)
string(FIND "${runner}" "\n:model_probe\n" probe_label)
if(help_label LESS 0 OR cpu_label LESS 0 OR probe_label LESS 0)
    message(FATAL_ERROR "Existing CPU command labels damaged")
endif()
foreach(pair IN ITEMS
    "set-cuda-root|set_cuda_root"
    "cuda-doctor|cuda_doctor"
    "model-cuda-full|model_cuda_full"
    "model-cuda-accept|model_cuda_accept")
    string(REPLACE "|" ";" fields "${pair}")
    list(GET fields 0 command)
    list(GET fields 1 label)
    set(route "if /I \"%NANSHE_ACTION%\"==\"${command}\" goto :${label}")
    string(FIND "${runner}" "${route}" found)
    string(FIND "${runner}" "\n:${label}\n" actual)
    string(FIND "${runner}" "\n:${label}\n" last REVERSE)
    if(found LESS 0 OR actual LESS cpu_label OR
       found GREATER help_label OR (NOT actual EQUAL last))
        message(FATAL_ERROR "Unsafe CUDA CMD dispatch/label for ${command}")
    endif()
endforeach()
foreach(required IN ITEMS
    "-DGGML_CUDA=OFF"
    "-DGGML_CUDA=ON"
    "-DCMAKE_CUDA_ARCHITECTURES=75"
    "NANSHE_CUDA_MODEL_BUILD"
    "nanshe_cuda_root.py"
    "model_cuda_accept_core"
    "NANSHE_CUDA_MODEL_CANON"
    "NANSHE_CPU_MODEL_CANON"
    "NANSHE_CUDA_BUILD:BOOL=ON"
    "nanshe_model_profiles.py"
    "model_accept_bad_args"
    "accept --granite"
    "call :model_cuda_accept_core")
    string(FIND "${runner}" "${required}" found)
    if(found LESS 0)
        message(FATAL_ERROR "CUDA CMD contract missing ${required}")
    endif()
endforeach()
# The saved-profile Python controller launches the CUDA smoke, and both
# direct CTest and the CMD/Python acceptance children require a local DLL path.
foreach(required IN ITEMS
    "nanshe_cuda_smoke.py"
    "def cuda_runtime_env("
    "cudart64_12.dll"
    "env=smoke_env")
    string(FIND "${profiles}" "${required}" found)
    if(found LESS 0)
        message(FATAL_ERROR "CUDA Python accept contract missing ${required}")
    endif()
endforeach()
foreach(required IN ITEMS
    "cudart64_12.dll"
    "set \"PATH=%NANSHE_SELECTED_CUDA_ROOT%\\bin;%PATH%\"")
    string(FIND "${runner}" "${required}" found)
    if(found LESS 0)
        message(FATAL_ERROR "CUDA CMD runtime contract missing ${required}")
    endif()
endforeach()
string(FIND "${project_cmake}" "PATH=path_list_prepend:" ctest_runtime)
if(ctest_runtime LESS 0)
    message(FATAL_ERROR "Native CUDA CTest runtime PATH not scoped to toolkit")
endif()
string(FIND "${prepare}" "win-x64-%NANSHE_CONFIG%-llama-cuda" cuda_output)
string(FIND "${prepare}" "win-x64-%NANSHE_CONFIG%-llama\"" cpu_output)
if(cuda_output LESS 0 OR cpu_output LESS 0)
    message(FATAL_ERROR "CUDA and CPU build outputs not separately configured")
endif()
message(STATUS "PASS: isolated CUDA/CPU CMD dispatch, output paths, build and smoke actions")
