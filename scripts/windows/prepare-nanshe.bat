@echo off
rem Salix Nanshe / ERIDU environment preparation (cmd.exe, C++17, x64).
rem CALL this file when the caller needs NANSHE_* variables to persist.
rem Deliberately does not pull, configure, build or overwrite files.

rem Accept the first-checkpoint shorthand environment variable during migration.
if not defined NANSHE_ROOT if defined NANSH_ROOT set "NANSHE_ROOT=%NANSH_ROOT%"
if not defined NANSHE_CONFIG if defined NANSH_CONFIG set "NANSHE_CONFIG=%NANSH_CONFIG%"
if not defined NANSHE_CUDA if defined NANSH_CUDA set "NANSHE_CUDA=%NANSH_CUDA%"
if not defined NANSHE_BUILD if defined NANSH_BUILD set "NANSHE_BUILD=%NANSH_BUILD%"
if not defined NANSHE_LOG_DIR if defined NANSH_LOG_DIR set "NANSHE_LOG_DIR=%NANSH_LOG_DIR%"
if not defined NANSHE_JOBS if defined NANSH_JOBS set "NANSHE_JOBS=%NANSH_JOBS%"
if not defined NANSHE_MODEL if defined NANSH_MODEL set "NANSHE_MODEL=%NANSH_MODEL%"
rem User-specific model locations are intentionally never stored in this repo.
rem Explicit environment overrides the private per-user configuration.
rem set-model writes only to LOCALAPPDATA; loading the path never loads a GGUF.
if not defined NANSHE_MODEL if defined LOCALAPPDATA if exist "%LOCALAPPDATA%\SalixNanshe\active_model.txt" set /p "NANSHE_MODEL="<"%LOCALAPPDATA%\SalixNanshe\active_model.txt"
set "NANSHE_CANDIDATE="
if defined NANSHE_ROOT set "NANSHE_CANDIDATE=%NANSHE_ROOT%"
if not defined NANSHE_CANDIDATE if exist "%~dp0..\..\src\core\IEngine.h" set "NANSHE_CANDIDATE=%~dp0..\.."
if not defined NANSHE_CANDIDATE for /f "delims=" %%R in ('git rev-parse --show-toplevel 2^>nul') do if exist "%%R\src\core\IEngine.h" set "NANSHE_CANDIDATE=%%R"
if not defined NANSHE_CANDIDATE if exist "%USERPROFILE%\repos\CPP\salix_nanshe\src\core\IEngine.h" set "NANSHE_CANDIDATE=%USERPROFILE%\repos\CPP\salix_nanshe"
if not defined NANSHE_CANDIDATE (
    echo [NANSHE] ERROR: Cannot locate the salix_nanshe checkout.
    echo [NANSHE] Run inside the checkout or set NANSHE_ROOT to its absolute path.
    exit /b 2
)
rem Canonicalize through cmd.exe's real current directory, including .. segments.
pushd "%NANSHE_CANDIDATE%" >nul 2>&1
if errorlevel 1 (
    echo [NANSHE] ERROR: Cannot enter checkout candidate "%NANSHE_CANDIDATE%".
    exit /b 2
)
set "NANSHE_ROOT=%CD%"
popd
set "NANSHE_CANDIDATE="
if not exist "%NANSHE_ROOT%\CMakeLists.txt" (
    echo [NANSHE] ERROR: Missing CMakeLists.txt at "%NANSHE_ROOT%".
    exit /b 2
)
if not exist "%NANSHE_ROOT%\src\core\IEngine.h" (
    echo [NANSHE] ERROR: Not a recognised Salix Nanshe source checkout.
    exit /b 2
)
set "NANSHE_VERIFIED_ROOT="
for /f "delims=" %%R in ('git -C "%NANSHE_ROOT%" rev-parse --show-toplevel 2^>nul') do set "NANSHE_VERIFIED_ROOT=%%R"
if not defined NANSHE_VERIFIED_ROOT (
    echo [NANSHE] ERROR: Git cannot identify the repository root.
    exit /b 2
)
rem Git for Windows may emit C:/... while cmd.exe reports C:\...
rem Canonicalize both via pushd/cd before comparing their identities.
pushd "%NANSHE_VERIFIED_ROOT%" >nul 2>&1
if errorlevel 1 (
    echo [NANSHE] ERROR: Git reported an inaccessible checkout root.
    exit /b 2
)
set "NANSHE_VERIFIED_ROOT=%CD%"
popd
if /I not "%NANSHE_ROOT%"=="%NANSHE_VERIFIED_ROOT%" (
    echo [NANSHE] ERROR: NANSHE_ROOT is not the Git checkout root.
    exit /b 2
)
set "NANSHE_VERIFIED_ROOT="
if not defined NANSHE_CONFIG set "NANSHE_CONFIG=Debug"
if /I not "%NANSHE_CONFIG%"=="Debug" if /I not "%NANSHE_CONFIG%"=="Release" (
    echo [NANSHE] ERROR: NANSHE_CONFIG must be Debug or Release.
    exit /b 2
)
if not defined NANSHE_CUDA set "NANSHE_CUDA=OFF"
if /I not "%NANSHE_CUDA%"=="ON" if /I not "%NANSHE_CUDA%"=="OFF" (
    echo [NANSHE] ERROR: NANSHE_CUDA must be ON or OFF.
    exit /b 2
)
if not defined NANSHE_JOBS set "NANSHE_JOBS=4"
if not defined NANSHE_BUILD set "NANSHE_BUILD=%NANSHE_ROOT%\out\win-x64-%NANSHE_CONFIG%"
if not defined NANSHE_LOG_DIR (
    if exist "%USERPROFILE%\Desktop\" (
        set "NANSHE_LOG_DIR=%USERPROFILE%\Desktop\SalixNanshe"
    ) else (
        set "NANSHE_LOG_DIR=%NANSHE_ROOT%\out\logs"
    )
)
rem The upload pair is published to Desktop; allow an explicit alternate path.
if not defined NANSHE_ARCHIVE_DIR set "NANSHE_ARCHIVE_DIR=%USERPROFILE%\Desktop"
set "NANSHE_DAEMON_EXE=%NANSHE_BUILD%\src\daemon\nanshe-d.exe"
set "NANSHE_CLIENT_EXE=%NANSHE_BUILD%\nanshe-win-client.exe"
set "NANSHE_DEMO_EXE=%NANSHE_BUILD%\nanshe-dev-server.exe"
if not defined NANSHE_MODEL_BUILD set "NANSHE_MODEL_BUILD=%NANSHE_ROOT%\out\win-x64-%NANSHE_CONFIG%-llama"
rem Isolated opt-in toolkit build never reuses the accepted CPU model cache.
if not defined NANSHE_CUDA_MODEL_BUILD set "NANSHE_CUDA_MODEL_BUILD=%NANSHE_ROOT%\out\win-x64-%NANSHE_CONFIG%-llama-cuda"
set "NANSHE_MODEL_EXE=%NANSHE_MODEL_BUILD%\nanshe-model-probe.exe"
set "NANSHE_MODEL_LOOPBACK_EXE=%NANSHE_MODEL_BUILD%\nanshe-model-loopback.exe"
echo [NANSHE] Root:   "%NANSHE_ROOT%"
echo [NANSHE] Build:  "%NANSHE_BUILD%"
echo [NANSHE] Config: %NANSHE_CONFIG% / portable core / CUDA=%NANSHE_CUDA% ^(unused until runtime port^)
echo [NANSHE] Logs:   "%NANSHE_LOG_DIR%"
exit /b 0
