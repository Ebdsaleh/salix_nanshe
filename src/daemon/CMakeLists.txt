# Existing OpenBSD daemon: not a Windows build target yet.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
    message(FATAL_ERROR "The current Nanshe daemon requires OpenBSD.")
endif()

add_executable(nanshe-d
    main.cpp
    ../platform/openbsd/OpenBSD_Daemon.cpp
    ../engine/llama/Llama_Engine.cpp
)

target_link_libraries(nanshe-d PRIVATE
    nanshe_core
    nanshe_gpu_policy
    llama
    util
)

if(MSVC)
    target_compile_options(nanshe-d PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe-d PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
