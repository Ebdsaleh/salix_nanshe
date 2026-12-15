@echo off
rem Safe installation of the two Nanshe launchers into the existing ERIDU scripts folder.
rem Existing different files are never replaced by this installer.
setlocal EnableExtensions DisableDelayedExpansion
set "NANSH_DEST=C:\Tools\scripts"
if not exist "%NANSH_DEST%\" (
    echo [NANSH] ERROR: "%NANSH_DEST%" does not exist. No changes made.
    exit /b 2
)
if exist "%NANSH_DEST%\prepare-nansh.bat" (
    fc /b "%~dp0prepare-nansh.bat" "%NANSH_DEST%\prepare-nansh.bat" >nul
    if errorlevel 1 (
        echo [NANSH] ERROR: Existing prepare-nansh.bat differs. Refusing overwrite.
        exit /b 3
    )
)
if exist "%NANSH_DEST%\nansh.bat" (
    fc /b "%~dp0nansh.bat" "%NANSH_DEST%\nansh.bat" >nul
    if errorlevel 1 (
        echo [NANSH] ERROR: Existing nansh.bat differs. Refusing overwrite.
        exit /b 3
    )
)
if not exist "%NANSH_DEST%\prepare-nansh.bat" (
    copy /b "%~dp0prepare-nansh.bat" "%NANSH_DEST%\prepare-nansh.bat" >nul
    if errorlevel 1 exit /b 1
)
if not exist "%NANSH_DEST%\nansh.bat" (
    copy /b "%~dp0nansh.bat" "%NANSH_DEST%\nansh.bat" >nul
    if errorlevel 1 exit /b 1
)
fc /b "%~dp0prepare-nansh.bat" "%NANSH_DEST%\prepare-nansh.bat" >nul
if errorlevel 1 exit /b 1
fc /b "%~dp0nansh.bat" "%NANSH_DEST%\nansh.bat" >nul
if errorlevel 1 exit /b 1
echo [NANSH] Installed/verified in "%NANSH_DEST%". No existing different files overwritten.
exit /b 0
