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
file(WRITE "${run}/console_output.txt"
    "BLOCKED stage=launcher command=python -I -B qualify_b03.py exit=2\n"
    "Local Python 3 or B03 driver unavailable. No candidate tests started.\n"
    "Required Nanshe 2a18384955eb82857f32592f9f2cff99943824f7 tree 2b3b2b9567680353e496518829389d9dc54d500b\n"
    "Required VCCC df058bcbaea2a710071f121efa1e8d723b735275 tree 90d39f34e608d69a1f3cfb83c7332c68658e83a8\n"
    "No native result. Historical B02 NATIVE_RED. Production HELD.\n")
include("${CMAKE_CURRENT_LIST_DIR}/package_evidence.cmake")
message("BLOCKED stage=launcher. Verified Desktop ZIP and SHA-256 file")
message("${unique_zip}")
message("${unique_sidecar}")
message("SHA-256 ${archive_sha}")
message("Use Add files and attach only the ZIP. Nothing was uploaded.")
