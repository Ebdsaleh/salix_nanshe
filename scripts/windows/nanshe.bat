@echo off
rem Salix Nanshe ERIDU commands. No implicit Git pull, cleanup, reset or service install.
setlocal EnableExtensions DisableDelayedExpansion
set "NANSHE_ACTION=%~1"
if "%NANSHE_ACTION%"=="" goto :help
if /I "%NANSHE_ACTION%"=="help" goto :help
call "%~dp0prepare-nanshe.bat"
if errorlevel 1 exit /b 2
if /I "%NANSHE_ACTION%"=="status" goto :status
if /I "%NANSHE_ACTION%"=="doctor" goto :doctor
if /I "%NANSHE_ACTION%"=="pull" goto :pull
if /I "%NANSHE_ACTION%"=="configure" goto :configure
if /I "%NANSHE_ACTION%"=="build" goto :build
if /I "%NANSHE_ACTION%"=="tests" goto :tests
if /I "%NANSHE_ACTION%"=="test" goto :tests
if /I "%NANSHE_ACTION%"=="full" goto :full
if /I "%NANSHE_ACTION%"=="run" goto :run
if /I "%NANSHE_ACTION%"=="client" goto :client
if /I "%NANSHE_ACTION%"=="coverage" goto :coverage
 echo [NANSHE] ERROR: Unknown command "%NANSHE_ACTION%".
 goto :help_error

:help
 echo Salix Nanshe - ERIDU native Windows workflow
 echo Usage: nanshe.bat ^<status^|doctor^|pull^|configure^|build^|tests^|full^|run^|client^|coverage^>
 echo   status     Repository SHA, branch and working-tree status (read-only)
 echo   doctor     Windows compiler, Ninja, CMake and CTest preflight
 echo   pull       Explicit clean-tree-only Git pull --ff-only
 echo   configure  Configure separate out\win-x64-Debug or Release build
 echo   build      Build the selected configuration
 echo   tests      CTest with discovery guard and retained output log
 echo   full       Configure + build + tests; does NOT pull automatically
 echo   run        Run daemon with GGUF path as second argument or NANSHE_MODEL
 echo   client     Run separate client executable
 echo   coverage   Not wired yet: fails explicitly rather than claiming coverage
 echo Set NANSHE_ROOT if checkout is not in the expected ERIDU directory.
 echo Optional: NANSHE_CONFIG=Release, NANSHE_CUDA=ON, NANSHE_BUILD, NANSHE_LOG_DIR.
 exit /b 0
:help_error
 exit /b 2

:status
 git -C "%NANSHE_ROOT%" log -1 --format="HEAD: %%H %%s"
 if errorlevel 1 exit /b 1
 git -C "%NANSHE_ROOT%" status --short --branch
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
     echo [NANSHE] ERROR: Start in the VS2022 x64 Developer Command Prompt.
     exit /b 1
 )
 if defined VSCMD_ARG_TGT_ARCH if /I not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
     echo [NANSHE] ERROR: Active VS target is not x64.
     exit /b 1
 )
 cmake --version
 ninja --version
 cl /? <nul >nul 2>&1
 if errorlevel 1 (
     echo [NANSHE] ERROR: MSVC compiler help probe failed.
     exit /b 1
 )
 echo [NANSHE] Doctor complete: Git, CMake, Ninja, CTest, and x64 MSVC detected.
 exit /b 0

:pull
 rem No reset, stash, clean, rebase, branch switching or force-push.
 for /f "delims=" %%S in ('git -C "%NANSHE_ROOT%" status --porcelain 2^>nul') do (
     echo [NANSHE] ERROR: Working tree is not clean. Pull cancelled.
     exit /b 3
 )
 git -C "%NANSHE_ROOT%" pull --ff-only
 exit /b %ERRORLEVEL%

:configure
 call "%~f0" doctor
 if errorlevel 1 exit /b 1
 echo [NANSHE] Configuring portable core and CTests ^(runtime OFF^) in "%NANSHE_BUILD%".
 cmake -S "%NANSHE_ROOT%" -B "%NANSHE_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%NANSHE_CONFIG% -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF
 if errorlevel 1 (
     echo [NANSHE] ERROR: Portable core CMake configuration failed.
     exit /b 1
 )
 exit /b 0

:build
 if not exist "%NANSHE_BUILD%\CMakeCache.txt" (
     echo [NANSHE] ERROR: No configured CMake build. Run nanshe configure.
     exit /b 2
 )
 cmake --build "%NANSHE_BUILD%" --parallel %NANSHE_JOBS%
 if errorlevel 1 exit /b 1
 exit /b 0

:tests
 if not exist "%NANSHE_BUILD%\CMakeCache.txt" (
     echo [NANSHE] ERROR: No configured CMake build. Run nanshe configure.
     exit /b 2
 )
 where ctest >nul 2>&1
 if errorlevel 1 exit /b 1
 if not exist "%NANSHE_LOG_DIR%" mkdir "%NANSHE_LOG_DIR%"
 if errorlevel 1 exit /b 1
 set "NANSHE_TEST_ID=%RANDOM%-%RANDOM%"
 set "NANSHE_DISCOVERY_LOG=%NANSHE_LOG_DIR%\nanshe-ctest-discovery-%NANSHE_TEST_ID%.txt"
 set "NANSHE_TEST_LOG=%NANSHE_LOG_DIR%\nanshe-ctest-%NANSHE_TEST_ID%.txt"
 if exist "%NANSHE_DISCOVERY_LOG%" exit /b 3
 if exist "%NANSHE_TEST_LOG%" exit /b 3
 ctest --test-dir "%NANSHE_BUILD%" -N >"%NANSHE_DISCOVERY_LOG%" 2>&1
 if errorlevel 1 (
     echo [NANSHE] ERROR: CTest discovery failed: "%NANSHE_DISCOVERY_LOG%"
     exit /b 1
 )
 findstr /C:"Total Tests: 0" "%NANSHE_DISCOVERY_LOG%" >nul
 if not errorlevel 1 (
     echo [NANSHE] ERROR: Zero registered CTest cases: not a PASS.
     echo [NANSHE] Discovery log: "%NANSHE_DISCOVERY_LOG%"
     exit /b 4
 )
 echo [NANSHE] Discovery log: "%NANSHE_DISCOVERY_LOG%"
 ctest --test-dir "%NANSHE_BUILD%" --output-on-failure --output-log "%NANSHE_TEST_LOG%"
 if errorlevel 1 (
     echo [NANSHE] RED: CTest failed. See "%NANSHE_TEST_LOG%"
     exit /b 1
 )
 echo [NANSHE] GREEN: Portable core CTest completed; Windows daemon still not implemented.
 echo [NANSHE] Test log: "%NANSHE_TEST_LOG%"
 exit /b 0

:full
 call "%~f0" configure
 if errorlevel 1 exit /b 1
 call "%~f0" build
 if errorlevel 1 exit /b 1
 call "%~f0" tests
 exit /b %ERRORLEVEL%

:run
 if not exist "%NANSHE_DAEMON_EXE%" (
     echo [NANSHE] ERROR: Daemon not built: "%NANSHE_DAEMON_EXE%"
     exit /b 2
 )
 set "NANSHE_REQUESTED_MODEL=%~2"
 if not defined NANSHE_REQUESTED_MODEL if defined NANSHE_MODEL set "NANSHE_REQUESTED_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_REQUESTED_MODEL (
     echo [NANSHE] ERROR: Specify GGUF: nanshe run "C:\models\example.gguf"
     exit /b 2
 )
 if not exist "%NANSHE_REQUESTED_MODEL%" (
     echo [NANSHE] ERROR: Model does not exist: "%NANSHE_REQUESTED_MODEL%"
     exit /b 2
 )
 "%NANSHE_DAEMON_EXE%" "%NANSHE_REQUESTED_MODEL%"
 exit /b %ERRORLEVEL%

:client
 if not exist "%NANSHE_CLIENT_EXE%" (
     echo [NANSHE] ERROR: Client not built: "%NANSHE_CLIENT_EXE%"
     exit /b 2
 )
 "%NANSHE_CLIENT_EXE%"
 exit /b %ERRORLEVEL%

:coverage
 echo [NANSHE] NOT IMPLEMENTED: No Nanshe coverage target or validated instrumented runner.
 echo [NANSHE] Cannot claim coverage until a coverage-capable test binary exists.
 exit /b 4
