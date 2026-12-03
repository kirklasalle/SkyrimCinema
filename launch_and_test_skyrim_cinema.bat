@echo off
setlocal EnableExtensions DisableDelayedExpansion

set "CHECK_ONLY=0"
if /I "%~1"=="--check-only" set "CHECK_ONLY=1"

set "REPO_DIR=%~dp0"
if "%REPO_DIR:~-1%"=="\" set "REPO_DIR=%REPO_DIR:~0,-1%"
set "BUILD_DIR=%REPO_DIR%\build\skse-release"
set "PROFILES_DIR=%REPO_DIR%\profiles"
set "ARCHIVE_DIR=%REPO_DIR%\out\log-archive"
if defined SKYRIM_DIR goto :skyrim_dir_ready
for /f "usebackq delims=" %%S in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "$found = ''; $app = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 489830','HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 489830' -ErrorAction SilentlyContinue | Select-Object -First 1; if ($app -and $app.InstallLocation -and (Test-Path -LiteralPath (Join-Path $app.InstallLocation 'SkyrimSE.exe'))) { $found = $app.InstallLocation }; if (-not $found) { $sp = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name 'SteamPath' -ErrorAction SilentlyContinue).SteamPath; if ($sp) { $sp = $sp -replace '/','\'; $libs = @($sp); $vdf = Join-Path $sp 'steamapps\libraryfolders.vdf'; if (Test-Path -LiteralPath $vdf) { foreach ($line in Get-Content -LiteralPath $vdf) { $parts = $line.Split([char]34); if ($parts.Count -ge 4 -and $parts[1] -eq 'path') { $libs += ($parts[3] -replace '\\\\','\') } } }; foreach ($lib in $libs) { $cand = Join-Path $lib 'steamapps\common\Skyrim Special Edition'; if (Test-Path -LiteralPath (Join-Path $cand 'SkyrimSE.exe')) { $found = $cand; break } } } }; Write-Output $found"`) do set "SKYRIM_DIR=%%S"
:skyrim_dir_ready
if not defined SKYRIM_DIR set "SKYRIM_DIR=C:\Program Files (x86)\Steam\steamapps\common\Skyrim Special Edition"
set "PLUGINS_DIR=%SKYRIM_DIR%\Data\SKSE\Plugins"
set "SRC_DLL=%BUILD_DIR%\SkyrimCinema.dll"
set "DST_DLL=%PLUGINS_DIR%\SkyrimCinema.dll"
set "ADDR_LIB=%PLUGINS_DIR%\versionlib-1-7-104-0.bin"

echo ============================================================================
echo  Skyrim Cinema - Preflight, Install Sync, Launch and Gate 1B Verification
echo ============================================================================
echo.

echo [Check 1/8] Verifying SkyrimSE.exe 1.7.104.0...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$exe = Join-Path $env:SKYRIM_DIR 'SkyrimSE.exe'; " ^
  "if (-not (Test-Path -LiteralPath $exe)) { Write-Error ('Missing: ' + $exe); exit 1 } " ^
  "$ver = (Get-Item -LiteralPath $exe).VersionInfo.FileVersion; " ^
  "Write-Output ('  Found SkyrimSE.exe version: ' + $ver); " ^
  "if ($ver -ne '1.7.104.0') { Write-Error ('Expected 1.7.104.0, found ' + $ver); exit 1 }"
if errorlevel 1 goto :fail

echo [Check 2/8] Verifying SKSE64 loader and runtime DLL...
if not exist "%SKYRIM_DIR%\skse64_loader.exe" (
    echo   ERROR: Missing "%SKYRIM_DIR%\skse64_loader.exe"
    goto :fail
)
if not exist "%SKYRIM_DIR%\skse64_1_7_104.dll" (
    echo   ERROR: Missing "%SKYRIM_DIR%\skse64_1_7_104.dll"
    goto :fail
)
echo   OK: skse64_loader.exe and skse64_1_7_104.dll present.

echo [Check 3/8] Verifying Address Library V5 (versionlib-1-7-104-0.bin)...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$bin = $env:ADDR_LIB; " ^
  "if (-not (Test-Path -LiteralPath $bin)) { Write-Error ('Missing: ' + $bin); exit 1 } " ^
  "$fs = [System.IO.File]::OpenRead($bin); " ^
  "try { " ^
  "  if ($fs.Length -lt 96) { Write-Error 'Address Library file smaller than 96-byte header.'; exit 1 } " ^
  "  $hdr = New-Object byte[] 96; " ^
  "  [void]$fs.Read($hdr, 0, 96); " ^
  "  $fmt = [BitConverter]::ToInt32($hdr, 0); " ^
  "  $v0 = [BitConverter]::ToUInt32($hdr, 4); $v1 = [BitConverter]::ToUInt32($hdr, 8); " ^
  "  $v2 = [BitConverter]::ToUInt32($hdr, 12); $v3 = [BitConverter]::ToUInt32($hdr, 16); " ^
  "  $ptr = [BitConverter]::ToUInt32($hdr, 84); $df = [BitConverter]::ToUInt32($hdr, 88); " ^
  "  $cnt = [BitConverter]::ToUInt32($hdr, 92); " ^
  "  $expected = 96 + ([int64]$cnt * 4); " ^
  "  if ($fmt -ne 5 -or $v0 -ne 1 -or $v1 -ne 7 -or $v2 -ne 104 -or $v3 -ne 0 -or $ptr -ne 8 -or $df -ne 0 -or $cnt -eq 0 -or $fs.Length -ne $expected) { " ^
  "    Write-Error ('Invalid V5 header/size: fmt=' + $fmt + ' ver=' + $v0 + '.' + $v1 + '.' + $v2 + '.' + $v3 + ' cnt=' + $cnt + ' len=' + $fs.Length); exit 1 " ^
  "  } " ^
  "  Write-Output ('  OK: Format 5, version 1.7.104.0, ' + $cnt + ' entries (' + $fs.Length + ' bytes).'); " ^
  "} finally { $fs.Close() }"
if errorlevel 1 goto :fail

if "%CHECK_ONLY%"=="1" (
    echo [Check 4/8] Verifying built SkyrimCinema.dll and live install ^(read-only --check-only^)...
) else (
    echo [Check 4/8] Verifying built SkyrimCinema.dll and syncing live install...
)
if not exist "%SRC_DLL%" (
    echo   ERROR: Built DLL missing at "%SRC_DLL%". Build skse-release first.
    goto :fail
)
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$checkOnly = ($env:CHECK_ONLY -eq '1'); " ^
  "$src = $env:SRC_DLL; $dst = $env:DST_DLL; " ^
  "$srcHash = (Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash; " ^
  "$needsCopy = -not (Test-Path -LiteralPath $dst); " ^
  "if (-not $needsCopy) { " ^
  "  $dstHash = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash; " ^
  "  if ($dstHash -ne $srcHash) { " ^
  "    if ($checkOnly) { Write-Output ('  WARN: Installed DLL hash differs from build (--check-only read-only, skipped copy).') } else { Write-Output '  Installed DLL hash differs; updating from build...'; $needsCopy = $true } " ^
  "  } " ^
  "} else { " ^
  "  if ($checkOnly) { Write-Output ('  WARN: Installed DLL missing at ""' + $dst + '"" (--check-only read-only, skipped copy).') } else { Write-Output '  Installed DLL missing; copying from build...' } " ^
  "} " ^
  "if ($needsCopy -and -not $checkOnly) { " ^
  "  Copy-Item -LiteralPath $src -Destination $dst -Force; " ^
  "  $verifyHash = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash; " ^
  "  if ($verifyHash -ne $srcHash) { Write-Error 'SHA-256 mismatch after copy.'; exit 1 } " ^
  "  Write-Output ('  OK: Installed DLL SHA-256 matches build (' + $verifyHash + ').'); " ^
  "} else { " ^
  "  Write-Output ('  OK: Built DLL SHA-256 ' + $srcHash + '.'); " ^
  "} " ^
  "$profSrc = $env:PROFILES_DIR; $profDst = Join-Path $env:PLUGINS_DIR 'SkyrimCinema\profiles'; " ^
  "if (Test-Path -LiteralPath $profSrc) { " ^
  "  if (-not $checkOnly -and -not (Test-Path -LiteralPath $profDst)) { New-Item -ItemType Directory -Path $profDst -Force | Out-Null }; " ^
  "  $synced = 0; $stale = 0; " ^
  "  Get-ChildItem -LiteralPath $profSrc -Filter '*.json' -File | ForEach-Object { " ^
  "    $dstProf = Join-Path $profDst $_.Name; " ^
  "    $sh = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash; " ^
  "    $needProf = -not (Test-Path -LiteralPath $dstProf); " ^
  "    if (-not $needProf) { if ((Get-FileHash -LiteralPath $dstProf -Algorithm SHA256).Hash -ne $sh) { $needProf = $true } }; " ^
  "    if ($needProf) { if ($checkOnly) { $stale++ } else { Copy-Item -LiteralPath $_.FullName -Destination $dstProf -Force } }; " ^
  "    $synced++ " ^
  "  }; " ^
  "  if ($checkOnly) { Write-Output ('  OK: Verified ' + $synced + ' repo profile(s) (read-only; ' + $stale + ' differ from live install).') } " ^
  "  else { Write-Output ('  OK: Synced/verified ' + $synced + ' camera profiles in ""' + $profDst + '"".') } " ^
  "}; " ^
  "$shotsSrc = Join-Path $profSrc 'shots'; $shotsDst = Join-Path $profDst 'shots'; " ^
  "if (Test-Path -LiteralPath $shotsSrc) { " ^
  "  if (-not $checkOnly -and -not (Test-Path -LiteralPath $shotsDst)) { New-Item -ItemType Directory -Path $shotsDst -Force | Out-Null }; " ^
  "  $sSynced = 0; $sStale = 0; " ^
  "  Get-ChildItem -LiteralPath $shotsSrc -Filter '*.json' -File | ForEach-Object { " ^
  "    $dstShot = Join-Path $shotsDst $_.Name; " ^
  "    $sh = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash; " ^
  "    $needShot = -not (Test-Path -LiteralPath $dstShot); " ^
  "    if (-not $needShot) { if ((Get-FileHash -LiteralPath $dstShot -Algorithm SHA256).Hash -ne $sh) { $needShot = $true } }; " ^
  "    if ($needShot) { if ($checkOnly) { $sStale++ } else { Copy-Item -LiteralPath $_.FullName -Destination $dstShot -Force } }; " ^
  "    $sSynced++ " ^
  "  }; " ^
  "  if ($checkOnly) { Write-Output ('  OK: Verified ' + $sSynced + ' shot preset(s) (read-only; ' + $sStale + ' differ from live install).') } " ^
  "  else { Write-Output ('  OK: Synced/verified ' + $sSynced + ' shot presets in ""' + $shotsDst + '"".') } " ^
  "}"
if errorlevel 1 goto :fail

echo [Check 5/8] Running C++ unit test suites...
if not exist "%BUILD_DIR%\replay_buffer_tests.exe" (
    echo   ERROR: Missing "%BUILD_DIR%\replay_buffer_tests.exe"
    goto :fail
)
if not exist "%BUILD_DIR%\director_tests.exe" (
    echo   ERROR: Missing "%BUILD_DIR%\director_tests.exe"
    goto :fail
)
"%BUILD_DIR%\replay_buffer_tests.exe"
if errorlevel 1 goto :fail
"%BUILD_DIR%\director_tests.exe"
if errorlevel 1 goto :fail

echo [Check 6/8] Validating camera profile JSON templates...
if not exist "%BUILD_DIR%\cinema_profiles.exe" (
    echo   ERROR: Missing "%BUILD_DIR%\cinema_profiles.exe"
    goto :fail
)
for %%F in ("%PROFILES_DIR%\*.json") do (
    "%BUILD_DIR%\cinema_profiles.exe" validate "%%~fF"
    if errorlevel 1 goto :fail
)

echo [Check 7/8] Checking SKSE log directory and running Skyrim processes...
for /f "usebackq delims=" %%D in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\Skyrim Special Edition\SKSE'"`) do set "SKSE_LOG_DIR=%%D"
if "%SKSE_LOG_DIR%"=="" (
    echo   ERROR: Could not resolve Documents SKSE log directory.
    goto :fail
)
echo   SKSE Log Dir: "%SKSE_LOG_DIR%"
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "if (Get-Process -Name 'SkyrimSE' -ErrorAction SilentlyContinue) { Write-Error 'SkyrimSE.exe is already running. Close it before testing.'; exit 1 }"
if errorlevel 1 goto :fail
echo   OK: No SkyrimSE.exe instance is currently running.

echo [Check 8/8] Checking Steam client status...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "if (Get-Process -Name 'steam' -ErrorAction SilentlyContinue) { exit 0 } else { exit 2 }"
if errorlevel 2 (
    if "%CHECK_ONLY%"=="1" (
        echo   INFO: steam.exe is not currently running ^(check-only mode continues^).
    ) else (
        echo   WARNING: steam.exe does not appear to be running.
        echo   Please start Steam and sign in before continuing, or press Ctrl+C to abort.
        pause
    )
) else (
    echo   OK: steam.exe is running.
)

if "%CHECK_ONLY%"=="1" (
    echo.
    echo ============================================================================
    echo  CHECK-ONLY COMPLETE: All 8 preflight checks passed. Skyrim was NOT launched.
    echo ============================================================================
    exit /b 0
)

echo.
echo [Launch] Archiving any previous SkyrimCinema.log...
if not exist "%ARCHIVE_DIR%" mkdir "%ARCHIVE_DIR%"
for /f "usebackq delims=" %%T in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "(Get-Date).ToString('yyyyMMdd-HHmmss')"`) do set "LAUNCH_STAMP=%%T"
if exist "%SKSE_LOG_DIR%\SkyrimCinema.log" (
    copy /Y "%SKSE_LOG_DIR%\SkyrimCinema.log" "%ARCHIVE_DIR%\SkyrimCinema-%LAUNCH_STAMP%.log" >nul
    echo   Archived prior log to "%ARCHIVE_DIR%\SkyrimCinema-%LAUNCH_STAMP%.log"
)

for /f "usebackq delims=" %%U in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "[DateTime]::UtcNow.ToString('o')"`) do set "LAUNCH_UTC=%%U"

echo [Launch] Starting Skyrim via skse64_loader.exe...
pushd "%SKYRIM_DIR%"
start "" "%SKYRIM_DIR%\skse64_loader.exe"
popd

echo.
echo   Waiting up to 60 seconds for SkyrimSE.exe to start...
set "GAME_PID="
for /f "usebackq delims=" %%P in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "$deadline = (Get-Date).AddSeconds(60); $pidOut = ''; while ((Get-Date) -lt $deadline) { $p = Get-Process -Name 'SkyrimSE' -ErrorAction SilentlyContinue | Select-Object -First 1; if ($p) { $pidOut = [string]$p.Id; break }; Start-Sleep -Milliseconds 500 }; Write-Output $pidOut"`) do set "GAME_PID=%%P"

if "%GAME_PID%"=="" (
    echo   WARNING: SkyrimSE.exe was not detected within 60 seconds.
    echo   If Steam took longer to start the game, close Skyrim when done and inspect "%SKSE_LOG_DIR%\SkyrimCinema.log".
) else (
    echo   Detected SkyrimSE.exe PID %GAME_PID%.
    echo   Reach the Main Menu ^(optionally load/start a game^), then Quit cleanly through the game menu.
    echo   Waiting for SkyrimSE.exe ^(PID %GAME_PID%^) to exit...
    powershell -NoProfile -ExecutionPolicy Bypass -Command ^
      "while (Get-Process -Id %GAME_PID% -ErrorAction SilentlyContinue) { Start-Sleep -Seconds 1 }"
    echo   SkyrimSE.exe has exited.
)

echo.
echo [Verify] Checking Gate 1B logs in "%SKSE_LOG_DIR%"...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$logPath = Join-Path $env:SKSE_LOG_DIR 'SkyrimCinema.log'; " ^
  "$skseLog = Join-Path $env:SKSE_LOG_DIR 'skse64.log'; " ^
  "$launchUtc = [DateTime]::Parse($env:LAUNCH_UTC).ToUniversalTime(); " ^
  "$pidStr = $env:GAME_PID; " ^
  "$ok = $true; " ^
  "if (-not (Test-Path -LiteralPath $logPath)) { Write-Host 'FAIL: SkyrimCinema.log was not created.' -ForegroundColor Red; exit 1 } " ^
  "$item = Get-Item -LiteralPath $logPath; " ^
  "if ($item.LastWriteTimeUtc -lt $launchUtc.AddSeconds(-5)) { Write-Host 'FAIL: SkyrimCinema.log was not updated during this launch.' -ForegroundColor Red; $ok = $false } " ^
  "$text = Get-Content -LiteralPath $logPath -Raw; " ^
  "Write-Host '--- SkyrimCinema.log ---'; Write-Host $text; " ^
  "if ($text -notmatch 'SkyrimCinema 0\.3\.0\.0 loaded on Skyrim runtime 1\.7\.104\.0') { Write-Host 'FAIL: Missing expected load banner for runtime 1.7.104.0.' -ForegroundColor Red; $ok = $false } " ^
  "if ($pidStr -and ($text -notmatch ('process ' + [regex]::Escape($pidStr)))) { Write-Host ('FAIL: Log PID does not match SkyrimSE.exe PID ' + $pidStr) -ForegroundColor Red; $ok = $false } " ^
  "if ($text -notmatch 'Lifecycle: game data loaded\.') { Write-Host 'FAIL: Missing Lifecycle: game data loaded.' -ForegroundColor Red; $ok = $false } " ^
  "if (Test-Path -LiteralPath $skseLog) { " ^
  "  $skseMatches = Select-String -LiteralPath $skseLog -Pattern 'SkyrimCinema'; " ^
  "  Write-Host '--- skse64.log (SkyrimCinema lines) ---'; " ^
  "  $skseMatches | ForEach-Object { Write-Host $_.Line }; " ^
  "} " ^
  "if ($ok) { Write-Host 'PASS: Gate 1B SkyrimCinema bootstrap verification succeeded.' -ForegroundColor Green; exit 0 } else { exit 1 }"
if errorlevel 1 goto :fail

echo.
pause
exit /b 0

:fail
echo.
echo ============================================================================
echo  FAILED: One or more Skyrim Cinema checks failed. See errors above.
echo ============================================================================
if "%CHECK_ONLY%"=="0" pause
exit /b 1
