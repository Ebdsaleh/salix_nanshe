cmake_minimum_required(VERSION 3.22)
# Only for failure to start the Python witness. Never runs a test or changes admission.
set(lookup [=[
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NansheKnown {
    [DllImport("shell32.dll", ExactSpelling=true)]
    public static extern int SHGetKnownFolderPath(ref Guid id, uint flags, IntPtr user, out IntPtr path);
}
'@
$id = [Guid]'b4bfcc3a-db2c-424c-b029-7fe99a87c641'
$mem = [IntPtr]::Zero
try {
    $hr = [NansheKnown]::SHGetKnownFolderPath([ref]$id,0,[IntPtr]::Zero,[ref]$mem)
    if ($hr -ne 0 -or $mem -eq [IntPtr]::Zero) { exit 2 }
    [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
    [Console]::WriteLine([Runtime.InteropServices.Marshal]::PtrToStringUni($mem))
} finally {
    if ($mem -ne [IntPtr]::Zero) { [Runtime.InteropServices.Marshal]::FreeCoTaskMem($mem) }
}
]=])
execute_process(COMMAND "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0/powershell.exe"
    -NoProfile -NonInteractive -Command "${lookup}" OUTPUT_VARIABLE folder
    RESULT_VARIABLE lookup_rc ERROR_QUIET ENCODING UTF-8 TIMEOUT 20
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT lookup_rc STREQUAL "0" OR NOT IS_ABSOLUTE "${folder}" OR NOT IS_DIRECTORY "${folder}")
    message(FATAL_ERROR "BLOCKED stage=known-folder Desktop unavailable. No archive delivered.")
endif()
set(NANSHE_ARCHIVE_DIR "${folder}")
if(NOT IS_ABSOLUTE "$ENV{TEMP}" OR NOT IS_DIRECTORY "$ENV{TEMP}")
    message(FATAL_ERROR "BLOCKED stage=bootstrap temporary directory unavailable")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/new_run_id.cmake"
    OUTPUT_VARIABLE NANSHE_RUN_ID OUTPUT_STRIP_TRAILING_WHITESPACE TIMEOUT 10
    COMMAND_ERROR_IS_FATAL ANY)
get_filename_component(NANSHE_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(temp "$ENV{TEMP}/B03-setup-${NANSHE_RUN_ID}")
if(EXISTS "${temp}" OR IS_SYMLINK "${temp}")
    message(FATAL_ERROR "BLOCKED stage=bootstrap collision")
endif()
set(NANSHE_EVIDENCE_ROOT "${temp}/runs")
set(run "${NANSHE_EVIDENCE_ROOT}/${NANSHE_RUN_ID}")
file(MAKE_DIRECTORY "${run}")
set(NANSHE_OUTCOME BLOCKED)
set(NANSHE_EXIT_CODE 2)
set(stage "$ENV{NANSHE_B03_STAGE}")
set(child "$ENV{NANSHE_B03_RC}")
if(NOT child MATCHES "^-?[0-9]+$")
    message(FATAL_ERROR "Missing launcher exit status")
endif()
set(command "python -I -B qualify_b03.py")
set(actual "not-run")
if(stage STREQUAL "driver-missing")
    set(command "locate integration/nsh2_sdp1/qualify_b03.py")
    set(detail "B03 script missing from the launcher checkout. Python was not invoked.")
elseif(stage STREQUAL "launch-storage")
    set(command "create private launch directory")
    set(detail "Temporary storage unavailable. Python was not invoked.")
elseif(stage STREQUAL "python-unavailable" OR stage STREQUAL "python-startup")
    set(actual "${child}")
    if(child STREQUAL "9009")
        set(detail "CMD could not resolve python. Check local Python 3 availability.")
    else()
        set(detail "No driver completion record. Check the captured startup diagnostic.")
        if(child MATCHES "^[1-9][0-9]*$")
            set(NANSHE_EXIT_CODE "${child}")
        endif()
    endif()
    set(log "$ENV{NANSHE_B03_BOOT}/startup.txt")
    if(EXISTS "${log}" AND NOT IS_SYMLINK "${log}")
        file(READ "${log}" err LIMIT 16384)
        string(REGEX REPLACE "[^\n]*([Tt][Oo][Kk][Ee][Nn]|[Pp]assword|[Ss]ecret|[Aa]uthorization)[^\n]*" "[redacted]" err "${err}")
        string(REGEX REPLACE "[\r\n]+$" "" err "${err}")
        file(WRITE "${run}/startup.txt" "${err}\n")
        string(SUBSTRING "${err}" 0 512 excerpt)
        message("Startup stderr (bounded): ${excerpt}")
    endif()
else()
    message(FATAL_ERROR "No confirmed launcher stage. Refusing synthetic diagnostic.")
endif()
string(TOLOWER "$ENV{NANSHE_ACTION}" action)
if(action STREQUAL "evidence")
    set(command "python -I -B nanshe_native.py")
    if(stage STREQUAL "driver-missing")
        set(command "locate scripts/windows/nanshe_native.py")
        set(detail "Canonical evidence driver is missing. Python was not invoked.")
    endif()
endif()
set(summary "BLOCKED stage=${stage} command=${command} child_exit=${actual} exit=${NANSHE_EXIT_CODE}")
message("${summary}\n${detail}")
file(WRITE "${run}/console_output.txt"
    "${summary}\n${detail}\n"
    "No native acceptance. Historical B02 NATIVE_RED. Production HELD.\n")
include("${CMAKE_CURRENT_LIST_DIR}/package_evidence.cmake")
message("BLOCKED stage=${stage}. Verified Desktop ZIP and SHA-256 file")
message("${unique_zip}")
message("${unique_sidecar}")
message("SHA-256 ${archive_sha}")
message("Use Add files and attach only the ZIP. Nothing was uploaded.")
