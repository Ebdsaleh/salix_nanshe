# Source-level regression gate for MSVC C4996 (NANSHE-ERIDU-C4996-R01).
#
# MSVC /W4 /WX turns C4996 ("This function or variable may be unsafe") into a build error
# (C2220). GCC and Clang do not warn, so Linux cannot catch it. This scan fails when
# Nanshe-owned C++ under src/ or tests/ calls one of the CRT functions MSVC deprecates. The only
# exceptions are the listed files, where the call is in code that is never compiled by MSVC.
#
#   cmake -DNANSHE_SOURCE_ROOT=<repo> -P NoMsvcDeprecatedCrt.cmake            (gate)
#   cmake -DNANSHE_SELF_TEST_DIR=<scratch dir> -P NoMsvcDeprecatedCrt.cmake   (detector self-test)
cmake_minimum_required(VERSION 3.20)

set(_crt "sscanf|fscanf|scanf|vsscanf|sprintf|vsprintf|swprintf|strcpy|strcat|strncpy|strncat|strtok|wcscpy|wcscat|wcsncpy|wcstok|fopen|freopen|_wfopen|getenv|_wgetenv|localtime|gmtime|ctime|asctime|strerror|mbstowcs|wcstombs|strdup|tmpnam|_snprintf|_vsnprintf|_open|_sopen|setmode|mktemp")
set(_pattern "(^|[^A-Za-z0-9_])(std::)?(${_crt})[ \t]*\\(")

# file;function;reason. Each entry must still match, so a stale exception is noticed.
set(_allow
  "src/platform/openbsd/OpenBSD_Daemon.cpp;strncpy;OpenBSD-only daemon"
  "src/platform/openbsd/OpenBSD_Daemon.cpp;strerror;OpenBSD-only daemon"
  "src/client/main.cpp;strncpy;Unix-socket client, not built on Windows"
  "src/core/ResourceGovernor.cpp;fopen;inside #elif defined(__linux__)"
  "src/core/ResourceGovernor.cpp;sscanf;inside #elif defined(__linux__)"
  "src/research/SearchProvider.cpp;getenv;non-MSVC branch, MSVC uses _dupenv_s")

# file(STRINGS) drops empty lines and splits at ';', so the line number is recomputed from the
# raw file text: the number of newlines before the first occurrence of the matched text.
# (A ';'-split fragment can only make the scan stricter, never hide a call.)
function(_scan_file path rel out_var)
  set(found "")
  file(READ "${path}" content)
  file(STRINGS "${path}" lines ENCODING UTF-8)
  foreach(line IN LISTS lines)
    set(code "${line}")
    string(FIND "${code}" "//" cut)
    if(cut GREATER -1)
      string(SUBSTRING "${code}" 0 ${cut} code)
    endif()
    if(code MATCHES "${_pattern}")
      set(fn "${CMAKE_MATCH_3}")
      string(FIND "${content}" "${line}" off)
      set(n "?")
      if(off GREATER -1)
        string(SUBSTRING "${content}" 0 ${off} before)
        string(REGEX MATCHALL "\n" nls "${before}")
        list(LENGTH nls n)
        math(EXPR n "${n} + 1")
      endif()
      list(APPEND found "${rel}:${n}:${fn}")
    endif()
  endforeach()
  set(${out_var} "${found}" PARENT_SCOPE)
endfunction()

if(DEFINED NANSHE_SELF_TEST_DIR)
  file(MAKE_DIRECTORY "${NANSHE_SELF_TEST_DIR}")
  file(WRITE "${NANSHE_SELF_TEST_DIR}/planted.cpp"
       "// std::sscanf(comment only, ignored)\n\nint f(const char* s){unsigned a=0; return std::sscanf(s, \"%u\", &a);}\nint g(){return sscanf_s(nullptr, nullptr);}\nint h(){return my_sscanf(1);}\n")
  _scan_file("${NANSHE_SELF_TEST_DIR}/planted.cpp" "planted.cpp" hits)
  if(NOT hits STREQUAL "planted.cpp:3:sscanf")
    message(FATAL_ERROR "detector self-test: expected exactly planted.cpp:3:sscanf (empty line 2 counted), got '${hits}'")
  endif()
  message(STATUS "GREEN: C4996 detector self-test (call found; comment, sscanf_s and my_sscanf ignored)")
  return()
endif()

if(NOT DEFINED NANSHE_SOURCE_ROOT)
  message(FATAL_ERROR "set NANSHE_SOURCE_ROOT")
endif()
file(GLOB_RECURSE files RELATIVE "${NANSHE_SOURCE_ROOT}"
     "${NANSHE_SOURCE_ROOT}/src/*.cpp" "${NANSHE_SOURCE_ROOT}/src/*.h" "${NANSHE_SOURCE_ROOT}/src/*.hpp"
     "${NANSHE_SOURCE_ROOT}/tests/*.cpp" "${NANSHE_SOURCE_ROOT}/tests/*.h")
list(FILTER files EXCLUDE REGEX "^tests/fixtures/")
list(SORT files)
set(unexpected "")
set(used_allow "")
foreach(rel IN LISTS files)
  _scan_file("${NANSHE_SOURCE_ROOT}/${rel}" "${rel}" hits)
  foreach(hit IN LISTS hits)
    string(REGEX MATCH "[^:]+$" fn "${hit}")
    set(ok FALSE)
    set(k 0)
    list(LENGTH _allow len)
    while(k LESS len)
      list(GET _allow ${k} af)
      math(EXPR k1 "${k} + 1")
      list(GET _allow ${k1} afn)
      if(rel STREQUAL af AND fn STREQUAL afn)
        set(ok TRUE)
        list(APPEND used_allow "${af}|${afn}")
      endif()
      math(EXPR k "${k} + 3")
    endwhile()
    if(NOT ok)
      list(APPEND unexpected "${hit}")
    endif()
  endforeach()
endforeach()
list(LENGTH files nfiles)
if(unexpected)
  string(REPLACE ";" "\n  " shown "${unexpected}")
  message(FATAL_ERROR "RED: MSVC-deprecated CRT call(s) (C4996 under /W4 /WX):\n  ${shown}\nUse a bounded portable alternative; do not suppress C4996.")
endif()
set(k 0)
list(LENGTH _allow len)
while(k LESS len)
  list(GET _allow ${k} af)
  math(EXPR k1 "${k} + 1")
  list(GET _allow ${k1} afn)
  list(FIND used_allow "${af}|${afn}" pos)
  if(pos EQUAL -1)
    message(FATAL_ERROR "RED: stale exception ${af} ${afn}: remove it from the allow list")
  endif()
  math(EXPR k "${k} + 3")
endwhile()
message(STATUS "GREEN: no MSVC-deprecated CRT calls in ${nfiles} Nanshe C++ files outside the listed non-MSVC code")
