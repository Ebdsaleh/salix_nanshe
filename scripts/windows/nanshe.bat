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
if /I "%NANSHE_ACTION%"=="demo" goto :demo
if /I "%NANSHE_ACTION%"=="run" goto :demo
 if not exist "%NANSHE_DEMO_EXE%" (
     echo [NANSHE] ERROR: DEV server executable not built: "%NANSHE_DEMO_EXE%"
     echo [NANSHE] Run nanshe full to build and test first.
     exit /b 2
 )
 echo [NANSHE] DEV ONLY: fake echo engine. No GGUF and no agent execution.
 "%NANSHE_DEMO_EXE%"
 exit /b %ERRORLEVEL%

:run
 echo [NANSHE] NOT IMPLEMENTED: Windows GGUF inference daemon is not ready.
 echo [NANSHE] For a labelled fake transport demo, use nanshe demo.
 exit /b 4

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
