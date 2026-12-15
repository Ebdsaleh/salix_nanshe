@echo off
rem Salix Nanshe / ERIDU environment preparation (cmd.exe, C++17, x64).
rem CALL this file when the caller needs NANSH_* variables to persist.
rem Deliberately does not pull, configure, build or overwrite files.

set "NANSH_CANDIDATE="
if defined NANSH_ROOT set "NANSH_CANDIDATE=%NANSH_ROOT%"
if not defined NANSH_CANDIDATE if exist "%~dp0..\..\src\core\IEngine.h" set "NANSH_CANDIDATE=%~dp0..\.."
if not defined NANSH_CANDIDATE for /f "delims=" %%R in ('git rev-parse --show-toplevel 2^>nul') do if exist "%%R\src\core\IEngine.h" set "NANSH_CANDIDATE=%%R"
if not defined NANSH_CANDIDATE if exist "%USERPROFILE%\repos\CPP\salix_nanshe\src\core\IEngine.h" set "NANSH_CANDIDATE=%USERPROFILE%\repos\CPP\salix_nanshe"
if not defined NANSH_CANDIDATE (
    echo [NANSH] ERROR: Cannot locate the salix_nanshe checkout.
    echo [NANSH] Run inside the checkout or set NANSH_ROOT to its absolute path.
    exit /b 2
)
for %%I in ("%NANSH_CANDIDATE%") do set "NANSH_ROOT=%%~fI"
set "NANSH_CANDIDATE="
if not exist "%NANSH_ROOT%\CMakeLists.txt" (
    echo [NANSH] ERROR: Missing CMakeLists.txt at "%NANSH_ROOT%".
    exit /b 2
)
if not exist "%NANSH_ROOT%\src\core\IEngine.h" (
    echo [NANSH] ERROR: Not a recognised Salix Nanshe source checkout.
    exit /b 2
)
set "NANSH_VERIFIED_ROOT="
for /f "delims=" %%R in ('git -C "%NANSH_ROOT%" rev-parse --show-toplevel 2^>nul') do set "NANSH_VERIFIED_ROOT=%%R"
if not defined NANSH_VERIFIED_ROOT (
    echo [NANSH] ERROR: Git cannot identify the repository root.
    exit /b 2
)
if /I not "%NANSH_ROOT%"=="%NANSH_VERIFIED_ROOT%" (
    echo [NANSH] ERROR: NANSH_ROOT is not the Git checkout root.
    exit /b 2
)
set "NANSH_VERIFIED_ROOT="
if not defined NANSH_CONFIG set "NANSH_CONFIG=Debug"
if /I not "%NANSH_CONFIG%"=="Debug" if /I not "%NANSH_CONFIG%"=="Release" (
    echo [NANSH] ERROR: NANSH_CONFIG must be Debug or Release.
    exit /b 2
)
if not defined NANSH_CUDA set "NANSH_CUDA=OFF"
if /I not "%NANSH_CUDA%"=="ON" if /I not "%NANSH_CUDA%"=="OFF" (
    echo [NANSH] ERROR: NANSH_CUDA must be ON or OFF.
    exit /b 2
)
if not defined NANSH_JOBS set "NANSH_JOBS=4"
if not defined NANSH_BUILD set "NANSH_BUILD=%NANSH_ROOT%\out\win-x64-%NANSH_CONFIG%"
if not defined NANSH_LOG_DIR (
    if exist "%USERPROFILE%\Desktop\" (
        set "NANSH_LOG_DIR=%USERPROFILE%\Desktop\SalixNanshe"
    ) else (
        set "NANSH_LOG_DIR=%NANSH_ROOT%\out\logs"
    )
)
set "NANSH_DAEMON_EXE=%NANSH_BUILD%\src\daemon\nanshe-d.exe"
set "NANSH_CLIENT_EXE=%NANSH_BUILD%\src\client\nanshe-cli.exe"
echo [NANSH] Root:   "%NANSH_ROOT%"
echo [NANSH] Build:  "%NANSH_BUILD%"
echo [NANSH] Config: %NANSH_CONFIG% / CPU-CUDA=%NANSH_CUDA%
echo [NANSH] Logs:   "%NANSH_LOG_DIR%"
exit /b 0
