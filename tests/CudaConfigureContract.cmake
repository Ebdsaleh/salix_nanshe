cmake_minimum_required(VERSION 3.21)
# Offline negative-only configure contract; never invokes nvcc or builds GGUF.
if(NOT DEFINED NANSHE_SOURCE_DIR OR NOT DEFINED NANSHE_TEST_ROOT OR
   NOT EXISTS "${NANSHE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "CUDA source/test root is unavailable")
endif()
string(RANDOM LENGTH 10 ALPHABET 0123456789abcdef id)
set(sandbox "${NANSHE_TEST_ROOT}/cuda_config_reject_${id}")
file(MAKE_DIRECTORY "${sandbox}")

function(expect_rejected name flag expected)
    set(out "${sandbox}/${name}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${NANSHE_SOURCE_DIR}" -B "${out}"
            -G Ninja
            -DBUILD_TESTING=OFF
            -DNANSHE_BUILD_RUNTIME=OFF
            -DNANSHE_CUDA_BUILD=ON
            ${flag}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE printed
        ERROR_VARIABLE error
        TIMEOUT 20)
    if(status EQUAL 0 OR
       NOT "${printed}\n${error}" MATCHES "${expected}")
        message(FATAL_ERROR "CUDA should have rejected ${name}: rc=${status}: ${printed} ${error}")
    endif()
endfunction()

# The CUDA build must not configure with a CPU-only ggml or no llama model.
expect_rejected("cpu_ggml" "-DNANSHE_ENABLE_LLAMA=ON;-DGGML_CUDA=OFF"
    "NANSHE_CUDA_BUILD requires")
expect_rejected("no_llama" "-DNANSHE_ENABLE_LLAMA=OFF;-DGGML_CUDA=ON"
    "NANSHE_CUDA_BUILD requires")
if(WIN32)
    expect_rejected("wrong_arch"
        "-DNANSHE_ENABLE_LLAMA=ON;-DGGML_CUDA=ON;-DCMAKE_CUDA_ARCHITECTURES=86"
        "requires CMAKE_CUDA_ARCHITECTURES=75")
    expect_rejected("absent_nvcc"
        "-DNANSHE_ENABLE_LLAMA=ON;-DGGML_CUDA=ON;-DCMAKE_CUDA_ARCHITECTURES=75;-DCUDAToolkit_ROOT=${sandbox}/missing"
        "CUDAToolkit_ROOT")
endif()
file(REMOVE_RECURSE "${sandbox}")
message(STATUS "PASS: fail-closed Nanshe CUDA configure contract; no compiler/model/GPU used")
