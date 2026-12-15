@echo off
rem Safe installation of the two Nanshe launchers into the existing ERIDU scripts folder.
rem Existing different files are never replaced by this installer.
setlocal EnableExtensions DisableDelayedExpansion
set "NANSH_DEST=C:\Tools\scripts"
if not exist "%NANSH_DEST%\" (
    echo [NANSHE] ERROR: "%NANSH_DEST%" does not exist. No changes made.
    exit /b 2
)
if exist "%NANSH_DEST%\prepare-nanshe.bat" (
    fc /b "%~dp0prepare-nanshe.bat" "%NANSH_DEST%\prepare-nanshe.bat" >nul
    if errorlevel 1 (
        echo [NANSHE] ERROR: Existing prepare-nanshe.bat differs. Refusing overwrite.
        exit /b 3
    )
)
if exist "%NANSH_DEST%\nanshe.bat" (
    fc /b "%~dp0nanshe.bat" "%NANSH_DEST%\nanshe.bat" >nul
    if errorlevel 1 (
        echo [NANSHE] ERROR: Existing nanshe.bat differs. Refusing overwrite.
        exit /b 3
    )
)
if not exist "%NANSH_DEST%\prepare-nanshe.bat" (
    copy /b "%~dp0prepare-nanshe.bat" "%NANSH_DEST%\prepare-nanshe.bat" >nul
    if errorlevel 1 exit /b 1
)
if not exist "%NANSH_DEST%\nanshe.bat" (
    copy /b "%~dp0nanshe.bat" "%NANSH_DEST%\nanshe.bat" >nul
    if errorlevel 1 exit /b 1
)
fc /b "%~dp0prepare-nanshe.bat" "%NANSH_DEST%\prepare-nanshe.bat" >nul
if errorlevel 1 exit /b 1
fc /b "%~dp0nanshe.bat" "%NANSH_DEST%\nanshe.bat" >nul
if errorlevel 1 exit /b 1
echo [NANSHE] Installed/verified in "%NANSH_DEST%". No existing different files overwritten.
exit /b 0
