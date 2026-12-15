@echo off
rem Salix Nanshe ERIDU commands. No implicit Git pull, cleanup, reset or service install.
setlocal EnableExtensions DisableDelayedExpansion
set "NANSH_ACTION=%~1"
if "%NANSH_ACTION%"=="" goto :help
if /I "%NANSH_ACTION%"=="help" goto :help
call "%~dp0prepare-nansh.bat"
if errorlevel 1 exit /b 2
if /I "%NANSH_ACTION%"=="status" goto :status
if /I "%NANSH_ACTION%"=="doctor" goto :doctor
if /I "%NANSH_ACTION%"=="pull" goto :pull
if /I "%NANSH_ACTION%"=="configure" goto :configure
if /I "%NANSH_ACTION%"=="build" goto :build
if /I "%NANSH_ACTION%"=="tests" goto :tests
if /I "%NANSH_ACTION%"=="test" goto :tests
if /I "%NANSH_ACTION%"=="full" goto :full
if /I "%NANSH_ACTION%"=="run" goto :run
if /I "%NANSH_ACTION%"=="client" goto :client
if /I "%NANSH_ACTION%"=="coverage" goto :coverage
 echo [NANSH] ERROR: Unknown command "%NANSH_ACTION%".
 goto :help_error

:help
 echo Salix Nanshe - ERIDU native Windows workflow
 echo Usage: nansh.bat ^<status^|doctor^|pull^|configure^|build^|tests^|full^|run^|client^|coverage^>
 echo   status     Repository SHA, branch and working-tree status (read-only)
 echo   doctor     Windows compiler, Ninja, CMake and CTest preflight
 echo   pull       Explicit clean-tree-only Git pull --ff-only
 echo   configure  Configure separate out\win-x64-Debug or Release build
 echo   build      Build the selected configuration
 echo   tests      CTest with discovery guard and retained output log
 echo   full       Configure + build + tests; does NOT pull automatically
 echo   run        Run daemon with GGUF path as second argument or NANSH_MODEL
 echo   client     Run separate client executable
 echo   coverage   Not wired yet: fails explicitly rather than claiming coverage
 echo Set NANSH_ROOT if checkout is not in the expected ERIDU directory.
 echo Optional: NANSH_CONFIG=Release, NANSH_CUDA=ON, NANSH_BUILD, NANSH_LOG_DIR.
 exit /b 0
:help_error
 exit /b 2

:status
 git -C "%NANSH_ROOT%" log -1 --format="HEAD: %%H %%s"
 if errorlevel 1 exit /b 1
 git -C "%NANSH_ROOT%" status --short --branch
 exit /b %ERRORLEVEL%

:doctor
 where git
 if errorlevel 1 exit /b 1
 where cmake
 if errorlevel 1 exit /b 1
 where ninja
 if errorlevel 1 exit /b 1
 where ctest
 if errorlevel 1 exit /b 1
 where cl
 if errorlevel 1 (
     echo [NANSH] ERROR: Start in the VS2022 x64 Developer Command Prompt.
     exit /b 1
 )
 if defined VSCMD_ARG_TGT_ARCH if /I not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
     echo [NANSH] ERROR: Active VS target is not x64.
     exit /b 1
 )
 cmake --version
 ninja --version
 cl /? >nul
 if errorlevel 1 exit /b 1
 cl /Bv
 exit /b 0

:pull
 rem No reset, stash, clean, rebase, branch switching or force-push.
 for /f "delims=" %%S in ('git -C "%NANSH_ROOT%" status --porcelain 2^>nul') do (
     echo [NANSH] ERROR: Working tree is not clean. Pull cancelled.
     exit /b 3
 )
 git -C "%NANSH_ROOT%" pull --ff-only
 exit /b %ERRORLEVEL%

:configure
 call "%~f0" doctor
 if errorlevel 1 exit /b 1
 echo [NANSH] Configuring CPU/CUDA=%NANSH_CUDA% in "%NANSH_BUILD%".
 cmake -S "%NANSH_ROOT%" -B "%NANSH_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%NANSH_CONFIG% -DBUILD_SHARED_LIBS=OFF -DGGML_CUDA=%NANSH_CUDA% -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_EXAMPLES=OFF
 if errorlevel 1 (
     echo [NANSH] ERROR: CMake configure failed. Current OpenBSD-only source is not Windows-ready.
     exit /b 1
 )
 exit /b 0

:build
 if not exist "%NANSH_BUILD%\CMakeCache.txt" (
     echo [NANSH] ERROR: No configured CMake build. Run nansh configure.
     exit /b 2
 )
 cmake --build "%NANSH_BUILD%" --parallel %NANSH_JOBS%
 if errorlevel 1 exit /b 1
 exit /b 0

:tests
 if not exist "%NANSH_BUILD%\CMakeCache.txt" (
     echo [NANSH] ERROR: No configured CMake build. Run nansh configure.
     exit /b 2
 )
 where ctest >nul 2>&1
 if errorlevel 1 exit /b 1
 if not exist "%NANSH_LOG_DIR%" mkdir "%NANSH_LOG_DIR%"
 if errorlevel 1 exit /b 1
 set "NANSH_TEST_ID=%RANDOM%-%RANDOM%"
 set "NANSH_DISCOVERY_LOG=%NANSH_LOG_DIR%\nansh-ctest-discovery-%NANSH_TEST_ID%.txt"
 set "NANSH_TEST_LOG=%NANSH_LOG_DIR%\nansh-ctest-%NANSH_TEST_ID%.txt"
 if exist "%NANSH_DISCOVERY_LOG%" exit /b 3
 if exist "%NANSH_TEST_LOG%" exit /b 3
 ctest --test-dir "%NANSH_BUILD%" -N >"%NANSH_DISCOVERY_LOG%" 2>&1
 if errorlevel 1 (
     echo [NANSH] ERROR: CTest discovery failed: "%NANSH_DISCOVERY_LOG%"
     exit /b 1
 )
 findstr /C:"Total Tests: 0" "%NANSH_DISCOVERY_LOG%" >nul
 if not errorlevel 1 (
     echo [NANSH] ERROR: Zero registered CTest cases: not a PASS.
     echo [NANSH] Discovery log: "%NANSH_DISCOVERY_LOG%"
     exit /b 4
 )
 echo [NANSH] Discovery log: "%NANSH_DISCOVERY_LOG%"
 ctest --test-dir "%NANSH_BUILD%" --output-on-failure --output-log "%NANSH_TEST_LOG%"
 if errorlevel 1 (
     echo [NANSH] RED: CTest failed. See "%NANSH_TEST_LOG%"
     exit /b 1
 )
 echo [NANSH] GREEN: CTest completed. See "%NANSH_TEST_LOG%"
 exit /b 0

:full
 call "%~f0" configure
 if errorlevel 1 exit /b 1
 call "%~f0" build
 if errorlevel 1 exit /b 1
 call "%~f0" tests
 exit /b %ERRORLEVEL%

:run
 if not exist "%NANSH_DAEMON_EXE%" (
     echo [NANSH] ERROR: Daemon not built: "%NANSH_DAEMON_EXE%"
     exit /b 2
 )
 set "NANSH_REQUESTED_MODEL=%~2"
 if not defined NANSH_REQUESTED_MODEL if defined NANSH_MODEL set "NANSH_REQUESTED_MODEL=%NANSH_MODEL%"
 if not defined NANSH_REQUESTED_MODEL (
     echo [NANSH] ERROR: Specify GGUF: nansh run "C:\models\example.gguf"
     exit /b 2
 )
 if not exist "%NANSH_REQUESTED_MODEL%" (
     echo [NANSH] ERROR: Model does not exist: "%NANSH_REQUESTED_MODEL%"
     exit /b 2
 )
 "%NANSH_DAEMON_EXE%" "%NANSH_REQUESTED_MODEL%"
 exit /b %ERRORLEVEL%

:client
 if not exist "%NANSH_CLIENT_EXE%" (
     echo [NANSH] ERROR: Client not built: "%NANSH_CLIENT_EXE%"
     exit /b 2
 )
 "%NANSH_CLIENT_EXE%"
 exit /b %ERRORLEVEL%

:coverage
 echo [NANSH] NOT IMPLEMENTED: No Nanshe coverage target or validated instrumented runner.
 echo [NANSH] Cannot claim coverage until a coverage-capable test binary exists.
 exit /b 4
