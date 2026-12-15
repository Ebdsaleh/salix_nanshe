# Tests compile real portable production code; no model, GPU, or socket needed.
add_executable(nanshe_core_contract_test
    PromptRequestProcessor.test.cpp
)
target_link_libraries(nanshe_core_contract_test PRIVATE nanshe_core)

if(MSVC)
    target_compile_options(nanshe_core_contract_test PRIVATE /W4 /WX)
else()
    target_compile_options(nanshe_core_contract_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

foreach(scenario IN ITEMS
    forward
    empty_prompt
    exact_limit
    over_limit
    multibyte_limit
    backend_failure
    zero_limit
    empty_response
)
    add_test(NAME "nanshe.core.${scenario}"
        COMMAND nanshe_core_contract_test "${scenario}")
endforeach()
