@echo off
rem Salix Nanshe ERIDU commands. No implicit Git pull, cleanup, reset or service install.
setlocal EnableExtensions DisableDelayedExpansion
rem Preserve the original source script directory across runner snapshots.
if not defined NANSHE_SCRIPT_DIR set "NANSHE_SCRIPT_DIR=%~dp0"
set "NANSHE_ACTION=%~1"
if "%NANSHE_ACTION%"=="" goto :help
if /I "%NANSHE_ACTION%"=="help" goto :help
if /I "%NANSHE_ACTION%"=="qualify-b03" goto :qualify_b03
if /I "%NANSHE_ACTION%"=="evidence" goto :native_evidence
if /I "%NANSHE_ACTION%"=="collect-evidence" goto :collect_evidence
call "%NANSHE_SCRIPT_DIR%prepare-nanshe.bat"
if errorlevel 1 exit /b 2
if /I "%NANSHE_ACTION%"=="status" goto :status
if /I "%NANSHE_ACTION%"=="doctor" goto :doctor
if /I "%NANSHE_ACTION%"=="pull" goto :pull
if /I "%NANSHE_ACTION%"=="sync-model" goto :sync_model_entry
if /I "%NANSHE_ACTION%"=="sync-model-stable" goto :sync_model
if /I "%NANSHE_ACTION%"=="accept-pinned" goto :accept_pinned_entry
if /I "%NANSHE_ACTION%"=="accept-pinned-stable" goto :accept_pinned
if /I "%NANSHE_ACTION%"=="archive-legacy" goto :archive_legacy
if /I "%NANSHE_ACTION%"=="configure" goto :configure
if /I "%NANSHE_ACTION%"=="build" goto :build
if /I "%NANSHE_ACTION%"=="tests" goto :tests
if /I "%NANSHE_ACTION%"=="test" goto :tests
if /I "%NANSHE_ACTION%"=="full" goto :full
if /I "%NANSHE_ACTION%"=="demo" goto :demo
if /I "%NANSHE_ACTION%"=="run" goto :run
if /I "%NANSHE_ACTION%"=="client" goto :client
if /I "%NANSHE_ACTION%"=="model-full" goto :model_full
if /I "%NANSHE_ACTION%"=="set-cuda-root" goto :set_cuda_root
if /I "%NANSHE_ACTION%"=="cuda-doctor" goto :cuda_doctor
if /I "%NANSHE_ACTION%"=="model-cuda-full" goto :model_cuda_full
if /I "%NANSHE_ACTION%"=="model-cuda-accept" goto :model_cuda_accept
if /I "%NANSHE_ACTION%"=="model-probe" goto :model_probe
if /I "%NANSHE_ACTION%"=="model-chat" goto :model_chat
if /I "%NANSHE_ACTION%"=="model-loopback" goto :model_loopback
if /I "%NANSHE_ACTION%"=="model-conversation" goto :model_conversation
if /I "%NANSHE_ACTION%"=="model-pipe" goto :model_pipe
if /I "%NANSHE_ACTION%"=="vccc-demo" goto :vccc_demo
if /I "%NANSHE_ACTION%"=="chat-tools" goto :chat_tools
if /I "%NANSHE_ACTION%"=="chat-tools-resume" goto :chat_tools_resume
if /I "%NANSHE_ACTION%"=="checkpoint-demo" goto :checkpoint_demo
if /I "%NANSHE_ACTION%"=="chat-tools-demo" goto :chat_tools_demo
if /I "%NANSHE_ACTION%"=="repo-answer-demo" goto :repo_answer_demo
if /I "%NANSHE_ACTION%"=="repo-explain-demo" goto :repo_explain_demo
if /I "%NANSHE_ACTION%"=="read-file" goto :read_file
if /I "%NANSHE_ACTION%"=="find-file" goto :find_file
if /I "%NANSHE_ACTION%"=="repo-search" goto :repo_search
if /I "%NANSHE_ACTION%"=="replay-model" goto :replay_model
if /I "%NANSHE_ACTION%"=="ground-file" goto :ground_file
if /I "%NANSHE_ACTION%"=="github-file" goto :github_file
if /I "%NANSHE_ACTION%"=="ground-github" goto :ground_github
if /I "%NANSHE_ACTION%"=="web-search" goto :web_search
if /I "%NANSHE_ACTION%"=="ground-web" goto :ground_web
if /I "%NANSHE_ACTION%"=="protocol-demo" goto :protocol_demo
if /I "%NANSHE_ACTION%"=="set-model" goto :set_model
if /I "%NANSHE_ACTION%"=="set-granite" goto :set_granite
if /I "%NANSHE_ACTION%"=="set-qwen4" goto :set_qwen4
if /I "%NANSHE_ACTION%"=="models-status" goto :models_status
if /I "%NANSHE_ACTION%"=="models-preflight" goto :models_preflight
if /I "%NANSHE_ACTION%"=="import-vccc-models" goto :import_vccc_models
if /I "%NANSHE_ACTION%"=="import-legacy-granite" goto :import_legacy_granite
if /I "%NANSHE_ACTION%"=="import-legacy-qwen4" goto :import_legacy_qwen4
if /I "%NANSHE_ACTION%"=="coverage" goto :coverage
 echo [NANSHE] ERROR: Unknown command "%NANSHE_ACTION%".
 goto :help_error

:help
 echo Salix Nanshe - ERIDU native Windows workflow
 echo   nanshe.bat qualify-b03 DRIVER_SHA  Isolated B03 Windows fixture. No pull or model.
 echo   nanshe.bat evidence backend  Local Granite and Qwen4 CPU and CUDA Debug comparison
 echo   nanshe.bat evidence [commit-SHA]  Validate clean test HEAD with x64 MSVC and deliver Desktop ZIP
 echo   Optional full SHA must equal HEAD. CPU fixture only. No model downloads.
 echo   nanshe.bat collect-evidence [commit-SHA]  Only collect previous local evidence
 echo   Shows the ZIP attachment path. No fetch, checkout or upload.
 echo   nanshe.bat help
 echo Usage: nanshe.bat ^<status^|doctor^|pull^|configure^|build^|tests^|full^|demo^|client^|run^|coverage^>
 echo   status     Repository SHA, branch and working-tree status (read-only)
 echo   doctor     Windows compiler, Ninja, CMake and CTest preflight
 echo   pull       Explicit clean-tree-only Git pull --ff-only
 echo   sync-model Clean-tree pull, CPU build/all tests, unique Desktop ZIP/log per run
 echo   accept-pinned SHA  Exact 40-hex HEAD + clean tree or STOP; NO pull; CPU build/all tests,
 echo              operator chat-tools probe, fixture byte diagnosis, unique Desktop ZIP/log
 echo   archive-legacy Explicitly archive/organize old flat CTest logs (no new tests)
 echo   configure  Configure separate out\win-x64-Debug or Release build
 echo   build      Build the selected configuration
 echo   tests      CTest with discovery guard and retained output log
 echo   full       Configure + build + tests; does NOT pull automatically
 echo   demo       Run explicit non-AI Windows echo server; Ctrl+C stops it
 echo   client     Connect an interactive DEV client (separate CMD)
 echo   run        Not available: model-backed Windows daemon still pending
 echo   model-full  Explicit CPU llama.cpp build plus all CTests in separate build dir
 echo   set-cuda-root PRIVATE per-user toolkit root: set-cuda-root "C:\Tools\Nvidia\CUDA\v12.9"
 echo   cuda-doctor Verify explicitly selected/private/discovered nvcc version
 echo   model-cuda-full Separate SM75 CUDA build and all dynamically discovered CTests
 echo   model-cuda-accept  Use saved Granite/Qwen GGUFs, source checkout and default 12 GPU layers
 echo   model-cuda-accept  Legacy explicit four-operand override remains supported
 echo   model-probe Run single-turn GGUF completion: nanshe model-probe "MODEL.gguf" "prompt"
 echo   model-chat  Granite 3.3 text-only instruction probe: nanshe model-chat "MODEL.gguf" "prompt"
 echo   model-pipe Operator-started real CPU Granite named pipe: model-pipe active_model "SOURCE_ROOT"
 echo   vccc-demo  Invoke VCCC real native integration using configured GGUF: vccc-demo "VCCC_ROOT" "SOURCE_ROOT"
 echo   model-loopback  One local CPU pipe exchange: model-loopback active_model [prompt]
 echo   model-conversation  Granite chat: model-conversation active_model [--replay FILE]
 echo   read-file   Explicit read-only excerpt: read-file "ALLOWED_ROOT" "relative.txt"
 echo   ground-file Operator-allowed Granite source answer: ground-file active_model "ROOT" "FILE" "LITERAL" "QUESTION"
 echo   find-file   Literal file search: find-file "ALLOWED_ROOT" "relative.txt" "text"
 echo   repo-search Explicit recursive repo READ: repo-search "ALLOWED_ROOT" "ASCII_LITERAL"
 echo   replay-model  Private logged Granite replay: replay-model active_model ^<--smoke^|"prompts.txt"^>
 echo   set-model  Legacy active_model path outside Git ^(unchanged^)
 echo   set-granite  Persist Granite GGUF privately, without changing legacy active_model
 echo   set-qwen4    Persist Qwen4 GGUF privately, independent from Granite
 echo   models-status  Validate both independent saved GGUFs and show origin/status
 echo   models-preflight Check saved GGUFs, source root, layers and CUDA toolkit
 echo   import-vccc-models  Explicit read-only import of BOTH VCCC saved profiles
 echo   import-legacy-granite  Explicit import of legacy active_model as Granite
 echo   import-legacy-qwen4    Explicit import of legacy active_model as Qwen
 echo   coverage   Not wired yet: fails explicitly rather than claiming coverage
 echo Set NANSHE_ROOT if checkout is not in the expected ERIDU directory.
 echo Optional: NANSHE_CONFIG=Release, NANSHE_CUDA=ON, NANSHE_BUILD, NANSHE_LOG_DIR.
 exit /b 0
:help_error
 exit /b 2

:native_evidence
 set "NANSHE_EVIDENCE_PROFILE="
 set "NANSHE_EVIDENCE_REV=%~2"
 if /I "%~2"=="backend" set "NANSHE_EVIDENCE_PROFILE=backend"
 if /I "%~2"=="resident" set "NANSHE_EVIDENCE_PROFILE=resident"
 if defined NANSHE_EVIDENCE_PROFILE set "NANSHE_EVIDENCE_REV="
 if not "%~3"=="" set "NANSHE_EVIDENCE_REV=invalid-extra-argument"
 set "NANSHE_B03_DRIVER=%~dp0nanshe_native.py"
 goto :evidence_boot

:qualify_b03
 set "NANSHE_B03_DRIVER=%~dp0..\..\integration\nsh2_sdp1\qualify_b03.py"
 goto :evidence_boot

:evidence_boot
 rem Only explicit qualification enters this block. Keep failure origins distinct.
 set "ERRORLEVEL="
 set "NANSHE_B03_BOOT="
 set "NANSHE_B03_RC=2"
 set "NANSHE_B03_STAGE=driver-missing"
 if not exist "%NANSHE_B03_DRIVER%" goto :b03_blocked
 set "NANSHE_B03_PIN=%~2"
 if not "%~3"=="" set "NANSHE_B03_PIN=invalid-extra-argument"
 set "PYTHON_MANAGER_AUTOMATIC_INSTALL=false"
 set "PYLAUNCHER_ALLOW_INSTALL="
 set "NANSHE_B03_STAGE=launch-storage"
 if not defined TEMP goto :b03_blocked
 set "NANSHE_B03_DIR=%TEMP%\Nanshe-launch-%RANDOM%-%RANDOM%-%RANDOM%"
 mkdir "%NANSHE_B03_DIR%"
 if not "%ERRORLEVEL%"=="0" goto :b03_blocked
 set "NANSHE_B03_BOOT=%NANSHE_B03_DIR%"
 python -I -B "%NANSHE_B03_DRIVER%" 2>"%NANSHE_B03_BOOT%\startup.txt"
 set "NANSHE_B03_RC=%ERRORLEVEL%"
 if exist "%NANSHE_B03_BOOT%\handled" goto :b03_handled
 set "NANSHE_B03_STAGE=python-startup"
 if "%NANSHE_B03_RC%"=="9009" set "NANSHE_B03_STAGE=python-unavailable"
 goto :b03_blocked

:b03_handled
 rem The driver already reported the result and the archive or recovery location.
 del /q "%NANSHE_B03_BOOT%\handled" "%NANSHE_B03_BOOT%\startup.txt"
 rd "%NANSHE_B03_BOOT%"
 exit /b %NANSHE_B03_RC%

:b03_blocked
 echo [NANSHE] BLOCKED stage=%NANSHE_B03_STAGE% - no confirmed evidence result.
 cmake -P "%~dp0b03_setup.cmake"
 if not "%ERRORLEVEL%"=="0" goto :b03_delivery_failed
 if "%NANSHE_B03_RC%"=="0" exit /b 2
 if "%NANSHE_B03_RC%"=="9009" exit /b 2
 exit /b %NANSHE_B03_RC%

:b03_delivery_failed
 echo [NANSHE] RED stage=bootstrap-delivery - no verified Desktop archive. Launcher status %NANSHE_B03_RC%.
 exit /b 1

:collect_evidence
 rem Direct dispatch before prepare. Never call sync-model or the native acceptance driver.
 set "NANSHE_COLLECTOR=%~dp0nanshe_evidence.py"
 rem A damaged checkout or explicit installed target must not fall through to a different copy.
 if not exist "%NANSHE_COLLECTOR%" if exist "%~dp0..\..\.git" goto :evidence_missing
 if not exist "%NANSHE_COLLECTOR%" if defined NANSHE_ROOT set "NANSHE_COLLECTOR=%NANSHE_ROOT%\scripts\windows\nanshe_evidence.py"
 if not exist "%NANSHE_COLLECTOR%" if defined NANSHE_ROOT goto :evidence_missing
 if not exist "%NANSHE_COLLECTOR%" set "NANSHE_COLLECTOR=%CD%\scripts\windows\nanshe_evidence.py"
 if not exist "%NANSHE_COLLECTOR%" set "NANSHE_COLLECTOR=%USERPROFILE%\repos\CPP\salix_nanshe\scripts\windows\nanshe_evidence.py"
 if not exist "%NANSHE_COLLECTOR%" goto :evidence_missing
 set "NANSHE_EVIDENCE_REV=%~2"
 if not "%~3"=="" set "NANSHE_EVIDENCE_REV=invalid-extra-argument"
 set "ERRORLEVEL="
 set "PYTHON_MANAGER_AUTOMATIC_INSTALL=false"
 set "PYLAUNCHER_ALLOW_INSTALL="
 python -I -B "%NANSHE_COLLECTOR%"
 set "NANSHE_COLLECT_RC=%ERRORLEVEL%"
 if "%NANSHE_COLLECT_RC%"=="9009" goto :evidence_missing
 exit /b %NANSHE_COLLECT_RC%

:evidence_missing
 echo [NANSHE] BLOCKED stage=launcher - local Python 3 or evidence collector unavailable. No ZIP created.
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
 rem Failed status is not a clean tree. Keep stderr and fail closed.
 for /f "delims=" %%S in ('git -C "%NANSHE_ROOT%" status --porcelain ^|^| echo STATUS_FAILED') do (
     echo [NANSHE] BLOCKED stage=pull-preflight - dirty tree or Git status failed. Pull cancelled.
     exit /b 3
 )
 echo [NANSHE] stage=pull - Git only. No qualification, build or tests.
 rem Git can replace this running script. Parse the return BEFORE that happens.
 rem Bare exit /b preserves the live Git status. Never expand ERRORLEVEL here.
 git -C "%NANSHE_ROOT%" pull --ff-only & exit /b



:sync_model_entry
 rem Git may update the very batch file cmd.exe is currently interpreting.
 rem Execute the complete sync-model pipeline from a unique immutable copy
 rem OUTSIDE the Git checkout. The original stops on the same CMD line
 rem that resumes after the child, so the rewritten file is not reread.
 if not exist "%NANSHE_LOG_DIR%" mkdir "%NANSHE_LOG_DIR%"
 if errorlevel 1 exit /b 3
 set "NANSHE_SNAPSHOT_DIR=%NANSHE_LOG_DIR%\runner-snapshots"
 if not exist "%NANSHE_SNAPSHOT_DIR%" mkdir "%NANSHE_SNAPSHOT_DIR%"
 if errorlevel 1 exit /b 3
 set "NANSHE_SNAPSHOT_ID="
 for /f "delims=" %%R in ('cmake -P "%NANSHE_SCRIPT_DIR%new_run_id.cmake"') do set "NANSHE_SNAPSHOT_ID=%%R"
 if not defined NANSHE_SNAPSHOT_ID (
     echo [NANSHE] RED: Could not allocate a safe runner snapshot identity.
     exit /b 3
 )
 set "NANSHE_SNAPSHOT_RUNNER=%NANSHE_SNAPSHOT_DIR%\nanshe-runner-%NANSHE_SNAPSHOT_ID%.bat"
 if exist "%NANSHE_SNAPSHOT_RUNNER%" (
     echo [NANSHE] RED: Runner snapshot filename collision.
     exit /b 3
 )
 copy /b "%~f0" "%NANSHE_SNAPSHOT_RUNNER%" >nul
 if errorlevel 1 (
     echo [NANSHE] RED: Could not preserve stable batch runner snapshot.
     exit /b 3
 )
 echo [NANSHE] Running from immutable external runner snapshot.
 rem IMPORTANT: one physical CMD line, including the exit. A pull may
 rem change this source batch while the child is executing. The parent
 rem must not fetch a subsequent line from its rewritten source.
 call "%NANSHE_SNAPSHOT_RUNNER%" sync-model-stable & exit /b

:sync_model
 rem Every sync-model invocation gets its own immutable evidence run folder.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 >"%NANSHE_EVIDENCE_DIR%\sync_model_provenance.txt" echo command=sync-model
 if errorlevel 1 exit /b 3
 echo [NANSHE] Evidence run: %NANSHE_RUN_ID%
 echo [NANSHE] Capturing build and CTests; full transcript prints at completion.
 call :sync_model_core >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>&1
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 set "NANSHE_OUTCOME=PASS"
 if not "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=FAIL"
 call :publish_evidence
 if errorlevel 1 (
     echo [NANSHE] RED: Evidence packaging failed. Original logs remain in "%NANSHE_EVIDENCE_DIR%".
     if "%NANSHE_RUN_RC%"=="0" exit /b 3
 )
 exit /b %NANSHE_RUN_RC%

:sync_model_core
 rem Preserve existing sequence and failure propagation: do not run a GGUF.
 call "%~f0" pull
 if errorlevel 1 exit /b 1
 git -C "%NANSHE_ROOT%" log -1 --oneline
 if errorlevel 1 exit /b 1
 call "%NANSHE_SCRIPT_DIR%prepare-nanshe.bat"
 if errorlevel 1 exit /b 1
 call "%~f0" model-full
 if errorlevel 1 exit /b 1
 call "%~f0" status
 exit /b %ERRORLEVEL%

:accept_pinned_entry
 rem Exact-source native acceptance. The pin is checked BEFORE anything is built, and the
 rem checkout is never pulled, reset, cleaned or checked out: a mismatch only stops.
 if "%~2"=="" (
     echo [NANSHE] RED: accept-pinned needs the exact 40-character candidate SHA. Nothing was built.
     exit /b 2
 )
 if not "%~3"=="" (
     echo [NANSHE] RED: accept-pinned takes exactly one SHA. Nothing was built.
     exit /b 2
 )
 where py >nul 2>&1
 if errorlevel 1 (
     echo [NANSHE] RED: Python 3 launcher required for the source pin check. Nothing was built.
     exit /b 2
 )
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_source_pin.py" check "%NANSHE_ROOT%" "%~2"
 if errorlevel 1 (
     echo [NANSHE] RED: Source pin check failed; stopped before any build. Nothing was changed.
     exit /b 4
 )
 if not exist "%NANSHE_LOG_DIR%" mkdir "%NANSHE_LOG_DIR%"
 if errorlevel 1 exit /b 3
 set "NANSHE_SNAPSHOT_DIR=%NANSHE_LOG_DIR%\runner-snapshots"
 if not exist "%NANSHE_SNAPSHOT_DIR%" mkdir "%NANSHE_SNAPSHOT_DIR%"
 if errorlevel 1 exit /b 3
 set "NANSHE_SNAPSHOT_ID="
 for /f "delims=" %%R in ('cmake -P "%NANSHE_SCRIPT_DIR%new_run_id.cmake"') do set "NANSHE_SNAPSHOT_ID=%%R"
 if not defined NANSHE_SNAPSHOT_ID (
     echo [NANSHE] RED: Could not allocate a safe runner snapshot identity.
     exit /b 3
 )
 set "NANSHE_SNAPSHOT_RUNNER=%NANSHE_SNAPSHOT_DIR%\nanshe-runner-%NANSHE_SNAPSHOT_ID%.bat"
 if exist "%NANSHE_SNAPSHOT_RUNNER%" (
     echo [NANSHE] RED: Runner snapshot filename collision.
     exit /b 3
 )
 copy /b "%~f0" "%NANSHE_SNAPSHOT_RUNNER%" >nul
 if errorlevel 1 (
     echo [NANSHE] RED: Could not preserve stable batch runner snapshot.
     exit /b 3
 )
 echo [NANSHE] Running pinned acceptance from immutable external runner snapshot.
 call "%NANSHE_SNAPSHOT_RUNNER%" accept-pinned-stable "%~2" & exit /b

:accept_pinned
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Pinned acceptance evidence run: %NANSHE_RUN_ID%
 echo [NANSHE] Capturing pin, build, CTests and operator probe; full transcript prints at completion.
 call :accept_pinned_core "%~2" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>&1
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 set "NANSHE_OUTCOME=PASS"
 if not "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=FAIL"
 call :publish_evidence
 if errorlevel 1 (
     echo [NANSHE] RED: Evidence packaging failed. Original logs remain in "%NANSHE_EVIDENCE_DIR%".
     if "%NANSHE_RUN_RC%"=="0" exit /b 3
 )
 exit /b %NANSHE_RUN_RC%

:accept_pinned_core
 rem Same build and tests as sync-model, without its pull. First failure wins the exit code,
 rem but later read-only steps still run so the evidence is complete.
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_source_pin.py" check "%NANSHE_ROOT%" "%~1" --record "%NANSHE_EVIDENCE_DIR%\pinned_source_before_build.txt"
 if errorlevel 1 (
     echo [NANSHE] RED: Source pin check failed inside the run; nothing was built.
     exit /b 4
 )
 git -C "%NANSHE_ROOT%" log -1 --oneline
 call "%NANSHE_SCRIPT_DIR%prepare-nanshe.bat"
 if errorlevel 1 exit /b 1
 set "NANSHE_PIN_RC=0"
 call "%~f0" model-full
 if errorlevel 1 set "NANSHE_PIN_RC=1"
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_source_pin.py" check "%NANSHE_ROOT%" "%~1" --record "%NANSHE_EVIDENCE_DIR%\pinned_source_after_build.txt"
 if errorlevel 1 (
     echo [NANSHE] RED: The checkout changed during the run; results do not describe the pinned source.
     if "%NANSHE_PIN_RC%"=="0" set "NANSHE_PIN_RC=4"
 )
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_source_pin.py" diagnose "%NANSHE_ROOT%" --record "%NANSHE_EVIDENCE_DIR%\fixture_bytes.txt"
 if errorlevel 1 echo [NANSHE] NOTE: fixture bytes differ from committed blobs; see fixture_bytes.txt. Nothing was changed.
 if exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" (
     py -3 "%NANSHE_SCRIPT_DIR%nanshe_operator_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" "%NANSHE_ROOT%" "%NANSHE_EVIDENCE_DIR%"
     if errorlevel 1 if "%NANSHE_PIN_RC%"=="0" set "NANSHE_PIN_RC=5"
 ) else (
     echo [NANSHE] RED: nanshe-model-conversation.exe was not built; operator probe NOT RUN.
     if "%NANSHE_PIN_RC%"=="0" set "NANSHE_PIN_RC=5"
 )
 call "%~f0" status
 echo [NANSHE] Pinned acceptance exit code %NANSHE_PIN_RC% (0 pass, 1 build/CTest, 4 source changed, 5 operator probe)
 exit /b %NANSHE_PIN_RC%

:begin_evidence
 if not defined NANSHE_ARCHIVE_DIR (
     echo [NANSHE] RED: No Desktop archive path. Set NANSHE_ARCHIVE_DIR.
     exit /b 3
 )
 if not exist "%NANSHE_ARCHIVE_DIR%\" (
     echo [NANSHE] RED: Desktop archive directory missing: "%NANSHE_ARCHIVE_DIR%".
     exit /b 3
 )
 set "NANSHE_RUN_ID="
 for /f "delims=" %%R in ('cmake -P "%NANSHE_SCRIPT_DIR%new_run_id.cmake"') do set "NANSHE_RUN_ID=%%R"
 if not defined NANSHE_RUN_ID (
     echo [NANSHE] RED: Could not create an evidence run ID.
     exit /b 3
 )
 set "NANSHE_EVIDENCE_ROOT=%NANSHE_LOG_DIR%\runs"
 set "NANSHE_EVIDENCE_DIR=%NANSHE_EVIDENCE_ROOT%\%NANSHE_RUN_ID%"
 if exist "%NANSHE_EVIDENCE_DIR%" (
     echo [NANSHE] RED: Evidence directory collision; refusing overwrite.
     exit /b 3
 )
 mkdir "%NANSHE_EVIDENCE_DIR%"
 if errorlevel 1 (
     echo [NANSHE] RED: Cannot create evidence directory.
     exit /b 3
 )
 exit /b 0

:publish_evidence
 cmake "-DNANSHE_EVIDENCE_ROOT:PATH=%NANSHE_EVIDENCE_ROOT%" "-DNANSHE_RUN_ID:STRING=%NANSHE_RUN_ID%" "-DNANSHE_ARCHIVE_DIR:PATH=%NANSHE_ARCHIVE_DIR%" "-DNANSHE_SOURCE_ROOT:PATH=%NANSHE_ROOT%" "-DNANSHE_OUTCOME:STRING=%NANSHE_OUTCOME%" "-DNANSHE_EXIT_CODE:STRING=%NANSHE_RUN_RC%" -P "%NANSHE_SCRIPT_DIR%package_evidence.cmake"
 if errorlevel 1 exit /b 1
 echo [NANSHE] Evidence ready: unique run-ID Desktop ZIP/log and latest aliases.
 exit /b 0

:archive_legacy
 rem This is EXPLICIT: do not silently move older root-level evidence.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 cmake "-DNANSHE_LOG_DIR:PATH=%NANSHE_LOG_DIR%" "-DNANSHE_RUN_ID:STRING=%NANSHE_RUN_ID%" "-DNANSHE_LEGACY_STAGE:STRING=PREPARE" -P "%NANSHE_SCRIPT_DIR%organize_legacy.cmake"
 if errorlevel 1 (
     echo [NANSHE] RED: Legacy evidence staging failed; originals untouched.
     exit /b 1
 )
 set "NANSHE_OUTCOME=MANUAL"
 set "NANSHE_RUN_RC=0"
 call :publish_evidence
 if errorlevel 1 exit /b 1
 cmake "-DNANSHE_LOG_DIR:PATH=%NANSHE_LOG_DIR%" "-DNANSHE_RUN_ID:STRING=%NANSHE_RUN_ID%" "-DNANSHE_LEGACY_STAGE:STRING=FINALIZE" -P "%NANSHE_SCRIPT_DIR%organize_legacy.cmake"
 if errorlevel 1 (
     echo [NANSHE] RED: ZIP exists but some old logs could not be relocated.
     exit /b 1
 )
 echo [NANSHE] GREEN: Older flat CTest logs organized after ZIP and SHA-256 verification.
 exit /b 0

:configure
 call "%~f0" doctor
 if errorlevel 1 exit /b 1
 echo [NANSHE] Configuring portable core and CTests ^(runtime OFF^) in "%NANSHE_BUILD%".
 cmake -S "%NANSHE_ROOT%" -B "%NANSHE_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%NANSHE_CONFIG% -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF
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
 if defined NANSHE_EVIDENCE_DIR (
     set "NANSHE_DISCOVERY_LOG=%NANSHE_EVIDENCE_DIR%\ctest-discovery-%NANSHE_TEST_ID%.txt"
     set "NANSHE_TEST_LOG=%NANSHE_EVIDENCE_DIR%\ctest-%NANSHE_TEST_ID%.txt"
 ) else (
     set "NANSHE_DISCOVERY_LOG=%NANSHE_LOG_DIR%\nanshe-ctest-discovery-%NANSHE_TEST_ID%.txt"
     set "NANSHE_TEST_LOG=%NANSHE_LOG_DIR%\nanshe-ctest-%NANSHE_TEST_ID%.txt"
 )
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
 echo [NANSHE] GREEN: Windows CTests completed; runtime and integration acceptance reported separately.
 echo [NANSHE] Test log: "%NANSHE_TEST_LOG%"
 exit /b 0

:full
 call "%~f0" configure
 if errorlevel 1 exit /b 1
 call "%~f0" build
 if errorlevel 1 exit /b 1
 call "%~f0" tests
 exit /b %ERRORLEVEL%

:demo
 if not exist "%NANSHE_DEMO_EXE%" (
     echo [NANSHE] ERROR: DEV server not built: "%NANSHE_DEMO_EXE%"
     echo [NANSHE] Run nanshe full to build/test before demo.
     exit /b 2
 )
 echo [NANSHE] DEV ONLY: fake echo engine; no model or agent operations.
 "%NANSHE_DEMO_EXE%"
 exit /b %ERRORLEVEL%

:run
 echo [NANSHE] NOT IMPLEMENTED: model-backed Windows daemon pending.
 echo [NANSHE] Use nanshe demo for local FAKE ECHO transport only.
 exit /b 4

:client
 if not exist "%NANSHE_CLIENT_EXE%" (
     echo [NANSHE] ERROR: Client not built: "%NANSHE_CLIENT_EXE%"
     exit /b 2
 )
 "%NANSHE_CLIENT_EXE%"
 exit /b %ERRORLEVEL%


:model_full
 rem Explicit opt-in model compilation; do not overwrite the accepted core build.
 call "%~f0" doctor
 if errorlevel 1 exit /b 1
 echo [NANSHE] Model build is CPU-only and opt-in. No GGUF is downloaded.
 echo [NANSHE] Model build root: "%NANSHE_MODEL_BUILD%"
 cmake -S "%NANSHE_ROOT%" -B "%NANSHE_MODEL_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%NANSHE_CONFIG% -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF -DNANSHE_ENABLE_LLAMA=ON -DGGML_CUDA=OFF -DGGML_NATIVE=OFF
 if errorlevel 1 (
     echo [NANSHE] RED: CPU llama.cpp CMake configuration failed.
     exit /b 1
 )
 cmake --build "%NANSHE_MODEL_BUILD%" --parallel %NANSHE_JOBS%
 if errorlevel 1 (
     echo [NANSHE] RED: CPU llama.cpp compile/link failed.
     exit /b 1
 )
 rem Reuse the normal guarded CTest runner, but target the isolated model tree.
 set "NANSHE_BUILD=%NANSHE_MODEL_BUILD%"
 call "%~f0" tests
 exit /b %ERRORLEVEL%

:set_cuda_root
 if "%~2"=="" (
     echo [NANSHE] RED: Missing explicit CUDA toolkit root.
     exit /b 2
 )
 where py >nul 2>&1
 if errorlevel 1 (
     echo [NANSHE] RED: Python 3 launcher required for safe per-user CUDA storage.
     exit /b 2
 )
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_cuda_root.py" set "%~2"
 exit /b %ERRORLEVEL%

:cuda_doctor
 where py >nul 2>&1
 if errorlevel 1 exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_cuda_root.py" doctor
 exit /b %ERRORLEVEL%

:model_cuda_full
 rem Deliberate, opt-in NVIDIA SM75 model build. CPU tree/cache stays untouched.
 call "%~f0" doctor
 if errorlevel 1 exit /b 1
 where py >nul 2>&1
 if errorlevel 1 (
     echo [NANSHE] RED: Python 3 launcher needed for private toolkit selection.
     exit /b 2
 )
 set "NANSHE_SELECTED_CUDA_ROOT="
 for /f "usebackq delims=" %%C in (`py -3 "%NANSHE_SCRIPT_DIR%nanshe_cuda_root.py" resolve`) do set "NANSHE_SELECTED_CUDA_ROOT=%%C"
 if not defined NANSHE_SELECTED_CUDA_ROOT (
     echo [NANSHE] RED: CUDA compiler/toolkit unavailable or unsafe.
     exit /b 2
 )
 rem Canonicalise even non-existent output names; reject .. aliases to CPU.
 for %%B in ("%NANSHE_MODEL_BUILD%") do set "NANSHE_CPU_MODEL_CANON=%%~fB"
 for %%B in ("%NANSHE_CUDA_MODEL_BUILD%") do set "NANSHE_CUDA_MODEL_CANON=%%~fB"
 if /I "%NANSHE_CUDA_MODEL_CANON%"=="%NANSHE_CPU_MODEL_CANON%" (
     echo [NANSHE] RED: CUDA output aliases accepted CPU model build tree.
     exit /b 2
 )
 rem Never reconfigure an existing CPU/non-CUDA cache into a CUDA cache.
 if exist "%NANSHE_CUDA_MODEL_BUILD%\CMakeCache.txt" (
     findstr /C:"NANSHE_CUDA_BUILD:BOOL=ON" "%NANSHE_CUDA_MODEL_BUILD%\CMakeCache.txt" >nul
     if errorlevel 1 (
         echo [NANSHE] RED: selected CUDA output already contains a non-CUDA/unknown cache.
         exit /b 2
     )
 )
 echo [NANSHE] CUDA TOOLKIT: "%NANSHE_SELECTED_CUDA_ROOT%"
 echo [NANSHE] CUDA SM: 75, GGML_CUDA=ON, build root "%NANSHE_CUDA_MODEL_BUILD%"
 "%NANSHE_SELECTED_CUDA_ROOT%\bin\nvcc.exe" --version
 if errorlevel 1 exit /b 2
 rem Native CUDA model executables need cudart64_12.dll at process startup.
 rem This PATH is scoped to the opt-in CUDA CMD child, never the machine PATH.
 if not exist "%NANSHE_SELECTED_CUDA_ROOT%\bin\cudart64_12.dll" (
     echo [NANSHE] RED: selected CUDA toolkit lacks bin\cudart64_12.dll.
     exit /b 2
 )
 set "PATH=%NANSHE_SELECTED_CUDA_ROOT%\bin;%PATH%"
 cmake -S "%NANSHE_ROOT%" -B "%NANSHE_CUDA_MODEL_BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%NANSHE_CONFIG% -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=ON -DNANSHE_BUILD_RUNTIME=OFF -DNANSHE_ENABLE_LLAMA=ON -DNANSHE_CUDA_BUILD=ON -DGGML_CUDA=ON -DGGML_NATIVE=OFF -DGGML_CUDA_CUB_3DOT2=OFF -DCMAKE_CUDA_ARCHITECTURES=75 "-DCUDAToolkit_ROOT:PATH=%NANSHE_SELECTED_CUDA_ROOT%" "-DCMAKE_CUDA_COMPILER:FILEPATH=%NANSHE_SELECTED_CUDA_ROOT%\bin\nvcc.exe"
 if errorlevel 1 (
     echo [NANSHE] RED: isolated SM75 CUDA configuration failed; CPU cache unchanged.
     exit /b 1
 )
 cmake --build "%NANSHE_CUDA_MODEL_BUILD%" --parallel %NANSHE_JOBS%
 if errorlevel 1 (
     echo [NANSHE] RED: isolated SM75 CUDA compile/link failed.
     exit /b 1
 )
 set "NANSHE_BUILD=%NANSHE_CUDA_MODEL_BUILD%"
 call "%~f0" tests
 exit /b %ERRORLEVEL%

:model_cuda_accept
 rem Preserve immutable evidence even on a failed private preflight. Both
 rem saved profiles are resolved by Python WITHOUT passing model paths through
 rem CMD's for /f, code page or unquoted environment expansion.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] CUDA acceptance run: %NANSHE_RUN_ID%
 echo [NANSHE] Validating both private GGUF profiles, CUDA toolkit and source root.
 call :model_cuda_accept_core "%~2" "%~3" "%~4" "%~5" "%~6" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>&1
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 (
     echo [NANSHE] RED: CUDA acceptance evidence archive failed; originals remain.
     exit /b 3
 )
 exit /b %NANSHE_RUN_RC%

:model_cuda_accept_core
 where py >nul 2>&1
 if errorlevel 1 (
     echo [NANSHE] RED: Python 3 launcher unavailable for private model preflight.
     exit /b 2
 )
 if not "%~5"=="" (
     echo [NANSHE] RED: model-cuda-accept accepts zero or four positional arguments.
     exit /b 2
 )
 if "%~1"=="" (
     if not "%~2"=="" goto :model_accept_bad_args
     if not "%~3"=="" goto :model_accept_bad_args
     if not "%~4"=="" goto :model_accept_bad_args
     goto :model_accept_saved
 )
 if "%~2"=="" goto :model_accept_bad_args
 if "%~3"=="" goto :model_accept_bad_args
 if "%~4"=="" goto :model_accept_bad_args
 rem Explicit legacy invocation retains its four original positions and wins
 rem over environment / saved per-user model settings.
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" accept --granite "%~1" --qwen4 "%~2" --root "%~3" --layers "%~4"
 exit /b %ERRORLEVEL%

:model_accept_saved
 rem Keep the Python call OUTSIDE CMD parentheses: %ERRORLEVEL% expanded
 rem inside an IF block can capture the stale pre-call zero (false PASS).
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" accept
 exit /b %ERRORLEVEL%

:model_accept_bad_args
 echo [NANSHE] RED: Specify no arguments for saved profiles, or all four legacy arguments.
 exit /b 2

:model_probe
 if not exist "%NANSHE_MODEL_EXE%" (
     echo [NANSHE] ERROR: Model probe binary missing. Run nanshe model-full.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Provide GGUF model path and prompt.
     exit /b 2
 )
 if "%~3"=="" (
     echo [NANSHE] ERROR: Provide a bounded single-turn prompt.
     exit /b 2
 )
 if not exist "%~2" (
     echo [NANSHE] ERROR: GGUF file does not exist: "%~2"
     exit /b 2
 )
 echo [NANSHE] LOCAL CPU GGUF raw-completion probe: no agents or service.
 "%NANSHE_MODEL_EXE%" "%~2" "%~3"
 exit /b %ERRORLEVEL%


:model_chat
 if not exist "%NANSHE_MODEL_EXE%" (
     echo [NANSHE] ERROR: Model probe binary missing. Run nanshe model-full.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Provide Granite 3.3 GGUF path and user text.
     exit /b 2
 )
 if "%~3"=="" (
     echo [NANSHE] ERROR: Provide a bounded chat input.
     exit /b 2
 )
 if not exist "%~2" (
     echo [NANSHE] ERROR: GGUF file does not exist: "%~2"
     exit /b 2
 )
 echo [NANSHE] LOCAL CPU Granite 3.3 text-only chat; no tools or sessions.
 "%NANSHE_MODEL_EXE%" --chat "%~2" "%~3"
 exit /b %ERRORLEVEL%


:model_loopback
 if not exist "%NANSHE_MODEL_LOOPBACK_EXE%" (
     echo [NANSHE] ERROR: Model loopback binary not built. Run nanshe model-full.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Provide active_model or a Granite 3.3 GGUF file path.
     exit /b 2
 )
 rem Resolve the exact active_model alias; retain explicit GGUF path support.
 set "NANSHE_LOOPBACK_MODEL=%~2"
 if /I "%~2"=="active_model" set "NANSHE_LOOPBACK_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_LOOPBACK_MODEL (
     echo [NANSHE] ERROR: active_model has no NANSHE_MODEL configured.
     exit /b 2
 )
 if not exist "%NANSHE_LOOPBACK_MODEL%" (
     echo [NANSHE] ERROR: GGUF file does not exist: "%NANSHE_LOOPBACK_MODEL%"
     exit /b 2
 )
 rem Keep a convenient safe example; optional third argument overrides it.
 set "NANSHE_LOOPBACK_PROMPT=Hello, please introduce yourself."
 if not "%~3"=="" set "NANSHE_LOOPBACK_PROMPT=%~3"
 echo [NANSHE] LOCAL CPU Granite model loopback: single request, no tools.
 "%NANSHE_MODEL_LOOPBACK_EXE%" "%NANSHE_LOOPBACK_MODEL%" "%NANSHE_LOOPBACK_PROMPT%"
 exit /b %ERRORLEVEL%



:repo_search
 rem Explicit root, bounded repository scan, no model or writes.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if not "%~4"=="" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-repo-search.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-repo-search.exe" "%~2" "%~3"
 exit /b %ERRORLEVEL%

:find_file
 rem Same allowlisted HANDLE reader: case-sensitive one-file literal search.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if "%~4"=="" exit /b 2
 if not "%~5"=="" exit /b 2
 set "NANSHE_FIND_EXE=%NANSHE_MODEL_BUILD%\nanshe-local-read.exe"
 if not exist "%NANSHE_FIND_EXE%" set "NANSHE_FIND_EXE=%NANSHE_BUILD%\nanshe-local-read.exe"
 if not exist "%NANSHE_FIND_EXE%" (
     echo [NANSHE] ERROR: Read-only executable not built; run sync-model.
     exit /b 2
 )
 "%NANSHE_FIND_EXE%" --find "%~2" "%~3" "%~4"
 exit /b %ERRORLEVEL%

:read_file
 rem Operator-selected directory allowlist; no model or auto tools.
 if "%~2"=="" (
     echo [NANSHE] ERROR: Supply an explicit allowed root directory.
     exit /b 2
 )
 if "%~3"=="" (
     echo [NANSHE] ERROR: Supply a relative file beneath that root.
     exit /b 2
 )
 if not "%~4"=="" (
     echo [NANSHE] ERROR: Unexpected extra read-file argument.
     exit /b 2
 )
 set "NANSHE_READ_EXE=%NANSHE_MODEL_BUILD%\nanshe-local-read.exe"
 if not exist "%NANSHE_READ_EXE%" set "NANSHE_READ_EXE=%NANSHE_BUILD%\nanshe-local-read.exe"
 if not exist "%NANSHE_READ_EXE%" (
     echo [NANSHE] ERROR: Reader executable absent. Run sync-model.
     exit /b 2
 )
 "%NANSHE_READ_EXE%" "%~2" "%~3"
 exit /b %ERRORLEVEL%
:protocol_demo
 rem Explicit three real NSH1 requests through supervised local child pipes.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Supervised model-backed framed protocol run: %NANSHE_RUN_ID%
 call :protocol_demo_core "%~2" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\runner_stderr.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Framed diagnostics and runner stderr retained privately.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:protocol_demo_core
 if "%~1"=="" exit /b 2
 set "NANSHE_STDIO_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_STDIO_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_STDIO_MODEL exit /b 2
 if not exist "%NANSHE_STDIO_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-stdio.exe" exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_stdio_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-stdio.exe" "%NANSHE_STDIO_MODEL%" "%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 exit /b %ERRORLEVEL%

:web_search
 if "%~2"=="" exit /b 2
 if not "%~3"=="" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-web-research.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-web-research.exe" "%~2"
 exit /b %ERRORLEVEL%

:ground_web
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Live Wikipedia research evidence: %NANSHE_RUN_ID%
 call :ground_web_core "%~2" "%~3" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private backend diagnostics retained.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:ground_web_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 set "NANSHE_WEB_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_WEB_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_WEB_MODEL exit /b 2
 if not exist "%NANSHE_WEB_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --answer-web "%NANSHE_WEB_MODEL%" "%~2"
 exit /b %ERRORLEVEL%

:github_file
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if "%~4"=="" exit /b 2
 if "%~5"=="" exit /b 2
 if "%~6"=="" exit /b 2
 if not "%~7"=="" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-github-read.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-github-read.exe" "%~2" "%~3" "%~4" "%~5" "%~6"
 exit /b %ERRORLEVEL%

:ground_github
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Grounded public pinned GitHub run: %NANSHE_RUN_ID%
 call :ground_github_core "%~2" "%~3" "%~4" "%~5" "%~6" "%~7" "%~8" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private diagnostics retained with evidence.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:ground_github_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if "%~4"=="" exit /b 2
 if "%~5"=="" exit /b 2
 if "%~6"=="" exit /b 2
 if "%~7"=="" exit /b 2
 set "NANSHE_GITHUB_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_GITHUB_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_GITHUB_MODEL exit /b 2
 if not exist "%NANSHE_GITHUB_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --answer-github "%NANSHE_GITHUB_MODEL%" "%~2" "%~3" "%~4" "%~5" "%~6" "%~7"
 exit /b %ERRORLEVEL%

:ground_file
 rem One explicit operator-selected local source. Never infer extra roots.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Grounded local Granite evidence: %NANSHE_RUN_ID%
 call :ground_file_core "%~2" "%~3" "%~4" "%~5" "%~6" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Backend diagnostics retained privately in run ZIP.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:ground_file_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if "%~4"=="" exit /b 2
 if "%~5"=="" exit /b 2
 set "NANSHE_GROUND_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_GROUND_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_GROUND_MODEL exit /b 2
 if not exist "%NANSHE_GROUND_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --answer-file "%NANSHE_GROUND_MODEL%" "%~2" "%~3" "%~4" "%~5"
 exit /b %ERRORLEVEL%

:replay_model
 rem Supervised, explicit private replay through the existing local CPU worker.
 rem Evidence remains outside source Git, including user prompts and answers.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Private Granite replay evidence: %NANSHE_RUN_ID%
 rem Keep backend stderr in a distinct private evidence member. It may
 rem emit during generation and otherwise corrupt structured replay lines.
 call :replay_model_core "%~2" "%~3" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private backend stderr: "%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 (
     echo [NANSHE] RED: Replay evidence packaging failed; original log preserved in "%NANSHE_EVIDENCE_DIR%".
     if "%NANSHE_RUN_RC%"=="0" exit /b 3
 )
 exit /b %NANSHE_RUN_RC%

:replay_model_core
 if "%~1"=="" (
     echo [NANSHE] ERROR: Supply active_model or a trusted GGUF path.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Supply the explicit private replay file path.
     exit /b 2
 )
 set "NANSHE_REPLAY_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_REPLAY_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_REPLAY_MODEL (
     echo [NANSHE] ERROR: active_model is not configured.
     exit /b 2
 )
 if not exist "%NANSHE_REPLAY_MODEL%" (
     echo [NANSHE] ERROR: Trusted Granite GGUF not found.
     exit /b 2
 )
 if /I not "%~2"=="--smoke" (
     if not exist "%~2" (
         echo [NANSHE] ERROR: Private replay file not found.
         exit /b 2
     )
 )
 set "NANSHE_REPLAY_EXE=%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe"
 if not exist "%NANSHE_REPLAY_EXE%" (
     echo [NANSHE] ERROR: Replay executable not built; run sync-model first.
     exit /b 2
 )
 echo [NANSHE] PRIVATE LOCAL MODEL REPLAY; THIS COMMAND DOES NOT RUN CTests.
 echo [NANSHE] Source revision:
 git -C "%NANSHE_ROOT%" log -1 --format="%%H"
 if /I "%~2"=="--smoke" (
     echo [NANSHE] Synthetic smoke fixture requested; no private replay file required.
     "%NANSHE_REPLAY_EXE%" --smoke "%NANSHE_REPLAY_MODEL%"
 ) else (
     "%NANSHE_REPLAY_EXE%" --replay "%NANSHE_REPLAY_MODEL%" "%~2"
 )
 exit /b %ERRORLEVEL%


:repo_explain_demo
 rem Real Granite explanation, source line context and deterministic expected facts.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Source-grounded C++ explanation demo: %NANSHE_RUN_ID%
 call :repo_explain_demo_core "%~2" "%~3" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\runner_stderr.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private partial child transcript and backend stderr archived.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:repo_explain_demo_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 set "NANSHE_EXPLAIN_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_EXPLAIN_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_EXPLAIN_MODEL exit /b 2
 if not exist "%NANSHE_EXPLAIN_MODEL%" exit /b 2
 if not exist "%~2\" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_chat_tools_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" "%NANSHE_EXPLAIN_MODEL%" "%~2" "%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt" --explain-only
 exit /b %ERRORLEVEL%

:repo_answer_demo
 rem Focused real-model /repo inference with separate immutable evidence.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Focused Granite repo-answer demo: %NANSHE_RUN_ID%
 call :repo_answer_demo_core "%~2" "%~3" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\runner_stderr.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private child stdout and backend diagnostics archived.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:repo_answer_demo_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 set "NANSHE_REPO_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_REPO_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_REPO_MODEL exit /b 2
 if not exist "%NANSHE_REPO_MODEL%" exit /b 2
 if not exist "%~2\" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_chat_tools_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" "%NANSHE_REPO_MODEL%" "%~2" "%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt" --repo-only
 exit /b %ERRORLEVEL%

:chat_tools_demo
 rem Four real model-backed local/GitHub/web turns in one supervised process.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Synthetic one-session grounded Granite demo: %NANSHE_RUN_ID%
 call :chat_tools_demo_core "%~2" "%~3" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\runner_stderr.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private model/backend diagnostics archived with run.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:chat_tools_demo_core
 if "%~1"=="" exit /b 2
 if "%~2"=="" exit /b 2
 set "NANSHE_TOOLS_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_TOOLS_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_TOOLS_MODEL exit /b 2
 if not exist "%NANSHE_TOOLS_MODEL%" exit /b 2
 if not exist "%~2\" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_chat_tools_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" "%NANSHE_TOOLS_MODEL%" "%~2" "%NANSHE_EVIDENCE_DIR%\model_backend_diagnostics.txt"
 exit /b %ERRORLEVEL%


:checkpoint_demo
 rem Two explicit, synthetic Granite sessions: save, exit, reload and recall.
 call :begin_evidence
 if errorlevel 1 exit /b 3
 echo [NANSHE] Private opt-in checkpoint demo: %NANSHE_RUN_ID%
 call :checkpoint_demo_core "%~2" >"%NANSHE_EVIDENCE_DIR%\console_output.txt" 2>"%NANSHE_EVIDENCE_DIR%\runner_stderr.txt"
 set "NANSHE_RUN_RC=%ERRORLEVEL%"
 type "%NANSHE_EVIDENCE_DIR%\console_output.txt"
 echo [NANSHE] Private source checkpoint file stays in this run directory.
 set "NANSHE_OUTCOME=FAIL"
 if "%NANSHE_RUN_RC%"=="0" set "NANSHE_OUTCOME=PASS"
 call :publish_evidence
 if errorlevel 1 exit /b 3
 exit /b %NANSHE_RUN_RC%

:checkpoint_demo_core
 if "%~1"=="" exit /b 2
 set "NANSHE_CHECKPOINT_MODEL=%~1"
 if /I "%~1"=="active_model" set "NANSHE_CHECKPOINT_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_CHECKPOINT_MODEL exit /b 2
 if not exist "%NANSHE_CHECKPOINT_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_checkpoint_probe.py" "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" "%NANSHE_CHECKPOINT_MODEL%" "%NANSHE_ROOT%" "%NANSHE_EVIDENCE_DIR%"
 exit /b %ERRORLEVEL%

:chat_tools
 rem Operator-selected local root; optional isolated private checkpoint dir.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if not "%~5"=="" exit /b 2
 set "NANSHE_CHAT_MODEL=%~2"
 if /I "%~2"=="active_model" set "NANSHE_CHAT_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_CHAT_MODEL exit /b 2
 if not exist "%NANSHE_CHAT_MODEL%" exit /b 2
 if not exist "%~3\" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 if "%~4"=="" (
     "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --chat-tools "%NANSHE_CHAT_MODEL%" "%~3"
 ) else (
     "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --chat-tools "%NANSHE_CHAT_MODEL%" "%~3" "%~4"
 )
 exit /b %ERRORLEVEL%

:chat_tools_resume
 rem Resume is explicitly invoked, never automatic.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if "%~4"=="" exit /b 2
 if "%~5"=="" exit /b 2
 if not "%~6"=="" exit /b 2
 set "NANSHE_RESUME_MODEL=%~2"
 if /I "%~2"=="active_model" set "NANSHE_RESUME_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_RESUME_MODEL exit /b 2
 if not exist "%NANSHE_RESUME_MODEL%" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" exit /b 2
 "%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe" --chat-tools "%NANSHE_RESUME_MODEL%" "%~3" "%~4" --resume "%~5"
 exit /b %ERRORLEVEL%



:vccc_demo
 rem Consolidated explicit VCCC->Nanshe real Granite model evidence.
 rem VCCC source root is provided; private GGUF from Nanshe's opt-in config.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if not "%~4"=="" exit /b 2
 if not exist "%~2\vccc.bat" (
     echo [Nanshe] RED: Explicit VCCC checkout has no vccc.bat.
     exit /b 2
 )
 if not defined NANSHE_MODEL exit /b 2
 if not exist "%NANSHE_MODEL%" (
     echo [Nanshe] RED: Configured local GGUF missing.
     exit /b 2
 )
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-pipe.exe" (
     echo [Nanshe] RED: Native real model-pipe EXE missing.
     exit /b 2
 )
 echo [Nanshe] Invoking VCCC attended, two-GGUF-plus-where integration.
 call "%~2\vccc.bat" nanshe-model-demo "%NANSHE_MODEL_BUILD%\nanshe-model-pipe.exe" "%NANSHE_MODEL%" "%~3"
 exit /b %ERRORLEVEL%


:model_pipe
 rem Explicit foreground model-backed current-user NSH1 pipe for VCCC.
 rem The ROOT parameter is compulsory: no automatic filesystem authority.
 if "%~2"=="" exit /b 2
 if "%~3"=="" exit /b 2
 if not "%~4"=="" exit /b 2
 set "NANSHE_PIPE_MODEL=%~2"
 if /I "%~2"=="active_model" set "NANSHE_PIPE_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_PIPE_MODEL exit /b 2
 if not exist "%NANSHE_PIPE_MODEL%" exit /b 2
 if not exist "%~3\" exit /b 2
 if not exist "%NANSHE_MODEL_BUILD%\nanshe-model-pipe.exe" (
     echo [Nanshe] RED: model pipe EXE missing; run sync-model first.
     exit /b 2
 )
 echo [Nanshe] Starting explicitly selected CPU Granite pipe (no service).
 echo [Nanshe] Accessible to current Windows user; Ctrl+C terminates.
 "%NANSHE_MODEL_BUILD%\nanshe-model-pipe.exe" "%NANSHE_PIPE_MODEL%" --root "%~3"
 exit /b %ERRORLEVEL%

:model_conversation
 set "NANSHE_CONVERSATION_EXE=%NANSHE_MODEL_BUILD%\nanshe-model-conversation.exe"
 if not exist "%NANSHE_CONVERSATION_EXE%" (
     echo [NANSHE] ERROR: Conversation executable missing. Run model-full.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Provide active_model or a trusted GGUF path.
     exit /b 2
 )
 set "NANSHE_CONVERSATION_MODEL=%~2"
 if /I "%~2"=="active_model" set "NANSHE_CONVERSATION_MODEL=%NANSHE_MODEL%"
 if not defined NANSHE_CONVERSATION_MODEL (
     echo [NANSHE] ERROR: No active model configured.
     exit /b 2
 )
 if not exist "%NANSHE_CONVERSATION_MODEL%" (
     echo [NANSHE] ERROR: Granite model file not found.
     exit /b 2
 )
 echo [NANSHE] LOCAL CPU Granite multi-turn demonstration, no tools or service.
 if /I "%~3"=="--replay" (
     if "%~4"=="" (
         echo [NANSHE] ERROR: Supply a private UTF-8 replay file.
         exit /b 2
     )
     "%NANSHE_CONVERSATION_EXE%" --replay "%NANSHE_CONVERSATION_MODEL%" "%~4"
 ) else (
     if not "%~3"=="" (
         echo [NANSHE] ERROR: Unknown model-conversation option.
         exit /b 2
     )
     "%NANSHE_CONVERSATION_EXE%" "%NANSHE_CONVERSATION_MODEL%"
 )
 exit /b %ERRORLEVEL%

:set_granite
 if "%~2"=="" (
     echo [NANSHE] RED: set-granite requires an existing absolute Granite GGUF path.
     exit /b 2
 )
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" set granite "%~2"
 exit /b %ERRORLEVEL%

:set_qwen4
 if "%~2"=="" (
     echo [NANSHE] RED: set-qwen4 requires an existing absolute Qwen4 GGUF path.
     exit /b 2
 )
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" set qwen4 "%~2"
 exit /b %ERRORLEVEL%

:models_status
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" status
 exit /b %ERRORLEVEL%

:models_preflight
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" preflight
 exit /b %ERRORLEVEL%

:import_vccc_models
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" import-vccc
 exit /b %ERRORLEVEL%

:import_legacy_granite
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" import-legacy granite
 exit /b %ERRORLEVEL%

:import_legacy_qwen4
 py -3 "%NANSHE_SCRIPT_DIR%nanshe_model_profiles.py" import-legacy qwen4
 exit /b %ERRORLEVEL%

:set_model
 rem Save only in this Windows user profile, never in the Git checkout.
 if not defined LOCALAPPDATA (
     echo [NANSHE] ERROR: LOCALAPPDATA unavailable. Set NANSHE_MODEL manually.
     exit /b 2
 )
 if "%~2"=="" (
     echo [NANSHE] ERROR: Provide the full path to an existing GGUF.
     exit /b 2
 )
 if not exist "%~2" (
     echo [NANSHE] ERROR: Specified model file does not exist.
     exit /b 2
 )
 if not exist "%LOCALAPPDATA%\SalixNanshe" mkdir "%LOCALAPPDATA%\SalixNanshe"
 if errorlevel 1 (
     echo [NANSHE] ERROR: Cannot create private model configuration folder.
     exit /b 2
 )
 >"%LOCALAPPDATA%\SalixNanshe\active_model.txt" <nul set /p "=%~2"
 if not exist "%LOCALAPPDATA%\SalixNanshe\active_model.txt" (
     echo [NANSHE] ERROR: Cannot write private model configuration.
     exit /b 2
 )
 set "NANSHE_VERIFY_MODEL="
 set /p "NANSHE_VERIFY_MODEL="<"%LOCALAPPDATA%\SalixNanshe\active_model.txt"
 if /I not "%NANSHE_VERIFY_MODEL%"=="%~2" (
     echo [NANSHE] ERROR: Saved model configuration failed verification.
     exit /b 2
 )
 echo [NANSHE] Saved active_model to per-user Local AppData, outside Git.
 exit /b 0

:coverage
 echo [NANSHE] NOT IMPLEMENTED: No Nanshe coverage target or validated instrumented runner.
 echo [NANSHE] Cannot claim coverage until a coverage-capable test binary exists.
 exit /b 4
