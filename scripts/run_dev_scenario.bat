@echo off
setlocal EnableExtensions EnableDelayedExpansion

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
for %%I in ("%SCRIPT_DIR%\..") do set "REPO_DIR=%%~fI"
set "SHOTS_DIR=%REPO_DIR%\profiles\shots"
set "DEFAULT_DEMO=%SCRIPT_DIR%\dev_scenarios\demo_01_tracking_zoom_rackfocus.json"

set "SCENARIO_ARG="
set "SHOT_QUERY="
set "SHOW_LIST=0"
set "FORCE_MENU=0"
set "STRESS_MODE=0"
set "STRESS_TIER=tier0"
set "CHECK_ONLY_ARG="

:parse_args
if "%~1"=="" goto args_done
if /I "%~1"=="--check-only" (
    set "CHECK_ONLY_ARG=--check-only"
    shift
    goto parse_args
)
if /I "%~1"=="--list" (
    set "SHOW_LIST=1"
    shift
    goto parse_args
)
if /I "%~1"=="--menu" (
    set "FORCE_MENU=1"
    shift
    goto parse_args
)
if /I "%~1"=="--shot" (
    if "%~2"=="" (
        echo ERROR: --shot requires a shot number or ID ^(run --list to see options^).
        exit /b 1
    )
    set "SHOT_QUERY=%~2"
    shift
    shift
    goto parse_args
)
if /I "%~1"=="--stress-telemetry" (
    set "STRESS_MODE=1"
    if not "%~2"=="" (
        set "NEXT_ARG=%~2"
        if not "!NEXT_ARG:~0,1!"=="-" (
            if /I not "!NEXT_ARG:~-5!"==".json" (
                set "STRESS_TIER=%~2"
                shift
            )
        )
    )
    shift
    goto parse_args
)
if "%SCENARIO_ARG%"=="" set "SCENARIO_ARG=%~1"
shift
goto parse_args

:args_done
if "%SHOW_LIST%"=="1" (
    call :print_catalog
    exit /b %errorlevel%
)

if "%SHOT_QUERY%"=="" if "%SCENARIO_ARG%"=="" (
    if "%FORCE_MENU%"=="1" goto show_interactive_menu
    if "%CHECK_ONLY_ARG%"=="" goto show_interactive_menu
    set "SCENARIO_ARG=%DEFAULT_DEMO%"
    goto scenario_resolved
)
goto resolve_target

:show_interactive_menu
call :print_catalog
echo.
set "PICK="
set /p "PICK=Enter shot # or ID ^(Enter = 0 Demo 01, Q = Quit^): "
if /I "%PICK%"=="Q" (
    echo Cancelled.
    exit /b 0
)
if "%PICK%"=="" (
    set "SHOT_QUERY=0"
) else (
    set "SHOT_QUERY=%PICK%"
)

:resolve_target
if not "%SHOT_QUERY%"=="" (
    set "RESOLVED_SHOT="
    for /f "usebackq delims=" %%R in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "$q = $env:SHOT_QUERY; $demo = $env:DEFAULT_DEMO; if ($q -eq '0' -or $q -ieq 'demo_01' -or $q -ieq 'demo_01_tracking_zoom_rackfocus') { Write-Output $demo; exit 0 }; $ranks = @{ scale=0; moves=1; lens=2; special=3; multicam=4 }; $shots = @(Get-ChildItem -LiteralPath $env:SHOTS_DIR -Filter '*.json' -File | ForEach-Object { $j = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json; $r = if ($ranks.ContainsKey([string]$j.category)) { $ranks[[string]$j.category] } else { 5 }; [pscustomobject]@{ Path=$_.FullName; Id=[string]$j.id; Rank=$r } } | Sort-Object Rank, Id); if ($q -match '^\d+$') { $idx = [int]$q; if ($idx -ge 1 -and $idx -le $shots.Count) { Write-Output $shots[$idx - 1].Path; exit 0 } }; $exact = @($shots | Where-Object { $_.Id -ieq $q -or ($_.Id + '.json') -ieq $q }); if ($exact.Count -eq 1) { Write-Output $exact[0].Path; exit 0 }; $sub = @($shots | Where-Object { $_.Id -ilike ('*' + $q + '*') }); if ($sub.Count -eq 1) { Write-Output $sub[0].Path; exit 0 }; exit 2"`) do set "RESOLVED_SHOT=%%R"
    if "!RESOLVED_SHOT!"=="" (
        echo ERROR: Unknown shot "!SHOT_QUERY!". Run "%~nx0 --list" to see valid shot numbers and IDs.
        exit /b 1
    )
    set "SCENARIO_ARG=!RESOLVED_SHOT!"
)

:scenario_resolved
if "%SCENARIO_ARG%"=="" set "SCENARIO_ARG=%DEFAULT_DEMO%"
for %%S in ("%SCENARIO_ARG%") do set "SKYRIM_CINEMA_DEV_SCENARIO=%%~fS"

if not exist "%SKYRIM_CINEMA_DEV_SCENARIO%" (
    echo ERROR: DEV scenario file not found: "%SKYRIM_CINEMA_DEV_SCENARIO%"
    exit /b 1
)

if not "%STRESS_MODE%"=="1" goto stress_done
set "STRESS_DIR=%REPO_DIR%\out\stress-reports"
if not exist "%STRESS_DIR%" mkdir "%STRESS_DIR%"
for /f %%T in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss"') do set "TS_STAMP=%%T"
set "SKYRIM_CINEMA_STRESS_TIER=%STRESS_TIER%"
set "SKYRIM_CINEMA_STRESS_TELEMETRY=%STRESS_DIR%\%STRESS_TIER%_%TS_STAMP%.csv"
:stress_done

setlocal DisableDelayedExpansion
echo ============================================================================
echo  Skyrim Cinema - Programmatic DEV Scenario Runner
echo    Scenario: "%SKYRIM_CINEMA_DEV_SCENARIO%"
if "%STRESS_MODE%"=="1" (
    echo    Stress  : ON ^(%SKYRIM_CINEMA_STRESS_TIER%^) -^> "%SKYRIM_CINEMA_STRESS_TELEMETRY%"
) else (
    echo    Stress  : OFF ^(pass --stress-telemetry [tier_tag] to record 1 Hz CSV^)
)
echo    Flow    : Autoload Save -^> Walk / Shift+F6 Record -^> Shift+F10 Stop
echo              -^> Shift+F8 Edit/Export -^> Render Preset Movie + Lower-Third
echo ============================================================================
echo.

call "%REPO_DIR%\launch_and_test_skyrim_cinema.bat" %CHECK_ONLY_ARG%
exit /b %errorlevel%

:print_catalog
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "Write-Host '============================================================================' -ForegroundColor Cyan;" ^
  "Write-Host ' Skyrim Cinema - Unified Cinematic Shot Library (DEV Runner)' -ForegroundColor Cyan;" ^
  "Write-Host '============================================================================' -ForegroundColor Cyan;" ^
  "Write-Host '  [0]  demo_01_tracking_zoom_rackfocus  (DEV Demo 01: 24mm->85mm Zoom & Rack Focus)';" ^
  "$ranks = @{ scale=0; moves=1; lens=2; special=3; multicam=4 };" ^
  "$titles = @{ scale='SHOT SCALE (EWS -> ECU)'; moves='CAMERA MOVES (Dolly / Crane / Orbit)'; lens='LENS & OPTICAL (Vertigo / Rack / Bokeh)'; special='PLAYER POV (1st/3rd Free / Dragon Soul) & SPECIAL'; multicam='MULTI-CAM COVERAGE' };" ^
  "$shots = @(Get-ChildItem -LiteralPath $env:SHOTS_DIR -Filter '*.json' -File | ForEach-Object { $j = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json; $r = if ($ranks.ContainsKey([string]$j.category)) { $ranks[[string]$j.category] } else { 5 }; [pscustomobject]@{ Id=[string]$j.id; Cat=[string]$j.category; Name=[string]$j.name; Rank=$r } } | Sort-Object Rank, Id);" ^
  "$lastCat = ''; $idx = 1;" ^
  "foreach ($s in $shots) { if ($s.Cat -ne $lastCat) { $lastCat = $s.Cat; $hdr = if ($titles.ContainsKey($lastCat)) { $titles[$lastCat] } else { $lastCat.ToUpper() }; Write-Host (''); Write-Host ('  --- ' + $hdr + ' ---') -ForegroundColor Yellow }; $num = ('[' + $idx + ']').PadRight(5); Write-Host ('  ' + $num + ' ' + $s.Id.PadRight(40) + ' ' + $s.Name); $idx++ };" ^
  "Write-Host ''; Write-Host 'Usage: run_dev_scenario.bat [--shot <#|id>] [--stress-telemetry tier0_baseline] [--check-only]';"
exit /b %errorlevel%
