param(
    [string]$Version = "0.4.0",
    [switch]$SkipBuild,
    [switch]$SkipCheckOnly,
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$VsDevCmd = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat"
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($VcpkgRoot)) {
    foreach ($candidate in @("C:\vcpkg", "D:\vcpkg", (Join-Path $env:USERPROFILE "vcpkg"))) {
        if (Test-Path -LiteralPath (Join-Path $candidate "scripts\buildsystems\vcpkg.cmake")) {
            $VcpkgRoot = $candidate
            break
        }
    }
}
if ([string]::IsNullOrWhiteSpace($VcpkgRoot)) {
    throw "VcpkgRoot is not set and vcpkg was not found in common locations. Set VCPKG_ROOT or pass -VcpkgRoot <path>."
}

$RepoRoot = Split-Path -Parent $PSScriptRoot
Push-Location $RepoRoot
try {
    Write-Host "============================================================================" -ForegroundColor Cyan
    Write-Host " Skyrim Cinema - Track E Release Packager (v$Version / AE 1.7.104.0)"
    Write-Host "============================================================================" -ForegroundColor Cyan

    if (-not (Test-Path -LiteralPath $VsDevCmd)) {
        throw "VsDevCmd.bat not found at '$VsDevCmd'."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"))) {
        throw "vcpkg.cmake not found under VcpkgRoot '$VcpkgRoot'."
    }

    if (-not $SkipBuild) {
        $presets = @("standalone-debug", "standalone-release", "skse-debug", "skse-release")
        foreach ($preset in $presets) {
            Write-Host "`n[Gate 1] Configure, Build (/W4 /WX), and Test preset '$preset'..." -ForegroundColor Yellow
            $cmdLine = "`"$VsDevCmd`" -arch=amd64 -host_arch=amd64 >nul && set `"VCPKG_ROOT=$VcpkgRoot`"&& cmake --preset $preset && cmake --build --preset $preset && ctest --preset $preset --output-on-failure"
            cmd.exe /c $cmdLine
            if ($LASTEXITCODE -ne 0) {
                throw "Preset '$preset' failed with exit code $LASTEXITCODE."
            }
        }
    } else {
        Write-Host "`n[Gate 1] Skipping CMake preset builds/tests (-SkipBuild specified)." -ForegroundColor DarkGray
    }

    $ReleaseDll = Join-Path $RepoRoot "build\skse-release\SkyrimCinema.dll"
    if (-not (Test-Path -LiteralPath $ReleaseDll)) {
        throw "Release DLL not found at '$ReleaseDll'. Run without -SkipBuild first."
    }

    Write-Host "`n[Gate 2] Auditing SKSE exports & DLL dependents via dumpbin..." -ForegroundColor Yellow
    $exportsOut = cmd.exe /c "`"$VsDevCmd`" -arch=amd64 -host_arch=amd64 >nul && dumpbin /exports `"$ReleaseDll`""
    if ($LASTEXITCODE -ne 0) {
        throw "dumpbin /exports failed with exit code $LASTEXITCODE."
    }
    $exportsText = $exportsOut -join "`n"
    Write-Host $exportsText

    if ($exportsText -notmatch "3\s+number of functions" -or $exportsText -notmatch "3\s+number of names") {
        throw "Unexpected export count in SkyrimCinema.dll (expected exactly 3 SKSE exports)."
    }
    foreach ($sym in @("SKSEPlugin_Load", "SKSEPlugin_Query", "SKSEPlugin_Version")) {
        if ($exportsText -notmatch [regex]::Escape($sym)) {
            throw "Required export '$sym' missing from SkyrimCinema.dll."
        }
    }

    $depsOut = cmd.exe /c "`"$VsDevCmd`" -arch=amd64 -host_arch=amd64 >nul && dumpbin /dependents `"$ReleaseDll`""
    if ($LASTEXITCODE -ne 0) {
        throw "dumpbin /dependents failed with exit code $LASTEXITCODE."
    }
    $depsText = $depsOut -join "`n"
    Write-Host $depsText

    $forbiddenDeps = @("MSVCP", "VCRUNTIME", "CONCRT", "ucrtbase", "avcodec", "avformat", "avutil", "swscale", "swresample")
    foreach ($badDep in $forbiddenDeps) {
        if ($depsText -match [regex]::Escape($badDep)) {
            throw "Forbidden dynamic runtime/codec dependency '$badDep' detected in SkyrimCinema.dll (static /MT + Windows inbox only)."
        }
    }
    Write-Host "OK: Verified exact 3 SKSE exports and zero non-inbox runtime/codec DLL dependencies." -ForegroundColor Green

    if (-not $SkipCheckOnly) {
        Write-Host "`n[Gate 3] Running launch_and_test_skyrim_cinema.bat --check-only..." -ForegroundColor Yellow
        cmd.exe /c "`"$(Join-Path $RepoRoot 'launch_and_test_skyrim_cinema.bat')`" --check-only"
        if ($LASTEXITCODE -ne 0) {
            throw "launch_and_test_skyrim_cinema.bat --check-only failed with exit code $LASTEXITCODE."
        }
    } else {
        Write-Host "`n[Gate 3] Skipping launch_and_test_skyrim_cinema.bat --check-only (-SkipCheckOnly specified)." -ForegroundColor DarkGray
    }

    Write-Host "`n[Gate 4] Staging clean Direct Steam / Local MO2 archive layout..." -ForegroundColor Yellow
    $ReleaseDir = Join-Path $RepoRoot "out\releases"
    $StageDir = Join-Path $ReleaseDir "stage"
    if (Test-Path -LiteralPath $StageDir) {
        Remove-Item -LiteralPath $StageDir -Recurse -Force
    }

    $StagePlugins = Join-Path $StageDir "Data\SKSE\Plugins"
    $StageProfiles = Join-Path $StagePlugins "SkyrimCinema\profiles"
    $StageDocs = Join-Path $StageDir "documents"
    New-Item -ItemType Directory -Path $StageProfiles -Force | Out-Null
    New-Item -ItemType Directory -Path $StageDocs -Force | Out-Null

    $StagedDll = Join-Path $StagePlugins "SkyrimCinema.dll"
    Copy-Item -LiteralPath $ReleaseDll -Destination $StagedDll -Force

    $ProfileFiles = Get-ChildItem -LiteralPath (Join-Path $RepoRoot "profiles") -Filter "*.json" -File
    if ($ProfileFiles.Count -lt 7) {
        throw "Expected at least 7 camera profile JSON files (6 built-in + custom sample); found $($ProfileFiles.Count)."
    }
    foreach ($pf in $ProfileFiles) {
        Copy-Item -LiteralPath $pf.FullName -Destination (Join-Path $StageProfiles $pf.Name) -Force
    }

    $ShotsSrcDir = Join-Path $RepoRoot "profiles\shots"
    $StageShots = Join-Path $StageProfiles "shots"
    $ShotFiles = @()
    if (Test-Path -LiteralPath $ShotsSrcDir) {
        New-Item -ItemType Directory -Path $StageShots -Force | Out-Null
        $ShotFiles = @(Get-ChildItem -LiteralPath $ShotsSrcDir -Filter "*.json" -File)
        foreach ($sf in $ShotFiles) {
            Copy-Item -LiteralPath $sf.FullName -Destination (Join-Path $StageShots $sf.Name) -Force
        }
    }

    foreach ($rootFile in @("README.md", "CHANGELOG.md", "LICENSE", "THIRD_PARTY_NOTICES.md")) {
        $src = Join-Path $RepoRoot $rootFile
        if (-not (Test-Path -LiteralPath $src)) {
            throw "Required release file missing: '$src'."
        }
        Copy-Item -LiteralPath $src -Destination (Join-Path $StageDir $rootFile) -Force
    }

    foreach ($docName in @("USER_GUIDE.md", "OPERATOR_EDITOR_GUIDE.md")) {
        $docSrc = Join-Path $RepoRoot (Join-Path "documents" $docName)
        if (-not (Test-Path -LiteralPath $docSrc)) {
            throw "Required documentation file missing: '$docSrc'."
        }
        Copy-Item -LiteralPath $docSrc -Destination (Join-Path $StageDocs $docName) -Force
    }

    # Enforce hygiene: zero .pdb and zero Nexus Mods / Vortex / FOMOD artifacts
    $stagedItems = Get-ChildItem -LiteralPath $StageDir -Recurse -Force
    foreach ($item in $stagedItems) {
        if ($item.Name -match '\.pdb$') {
            throw "Forbidden debug symbol file staged: $($item.FullName)"
        }
        if ($item.FullName -match '(?i)(fomod|ModuleConfig\.xml|nexus|vortex)') {
            throw "Forbidden Nexus/Vortex/FOMOD artifact staged: $($item.FullName)"
        }
    }
    Write-Host "OK: Staging verified cleanly (zero .pdb files, zero Nexus/FOMOD files, $($ProfileFiles.Count) profiles, $($ShotFiles.Count) shot presets)." -ForegroundColor Green

    Write-Host "`n[Gate 5] Creating release zip and SHA256SUMS.txt..." -ForegroundColor Yellow
    $ZipName = "SkyrimCinema-v$Version-ae1.7.104.zip"
    $ZipPath = Join-Path $ReleaseDir $ZipName
    if (Test-Path -LiteralPath $ZipPath) {
        Remove-Item -LiteralPath $ZipPath -Force
    }

    Compress-Archive -Path (Join-Path $StageDir "*") -DestinationPath $ZipPath -Force

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zipReader = [System.IO.Compression.ZipFile]::OpenRead($ZipPath)
    try {
        $entries = @($zipReader.Entries | Where-Object { -not [string]::IsNullOrEmpty($_.Name) } | Sort-Object FullName)
        $hasDll = $false
        Write-Host "`nArchive Contents ($($entries.Count) files):" -ForegroundColor Cyan
        foreach ($e in $entries) {
            $norm = $e.FullName -replace '\\', '/'
            Write-Host ("  {0,10} bytes  {1}" -f $e.Length, $norm)
            if ($norm -eq "Data/SKSE/Plugins/SkyrimCinema.dll") {
                $hasDll = $true
            }
            if ($norm -match '\.pdb$' -or $norm -match '(?i)(fomod|ModuleConfig\.xml|nexus|vortex)') {
                throw "Forbidden entry inside release zip: $norm"
            }
        }
        if (-not $hasDll) {
            throw "Archive missing Data/SKSE/Plugins/SkyrimCinema.dll"
        }
    } finally {
        $zipReader.Dispose()
    }

    $ZipHash = (Get-FileHash -LiteralPath $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    $DllHash = (Get-FileHash -LiteralPath $StagedDll -Algorithm SHA256).Hash.ToLowerInvariant()
    $ShaFile = Join-Path $ReleaseDir "SHA256SUMS.txt"
    $ShaLines = @(
        "$ZipHash  $ZipName",
        "$DllHash  Data/SKSE/Plugins/SkyrimCinema.dll"
    )
    $Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllLines($ShaFile, $ShaLines, $Utf8NoBom)

    Remove-Item -LiteralPath $StageDir -Recurse -Force

    $ZipSizeMiB = [Math]::Round((Get-Item -LiteralPath $ZipPath).Length / 1MB, 2)
    Write-Host "`n============================================================================" -ForegroundColor Green
    Write-Host " PASS: Track E Release Package Ready" -ForegroundColor Green
    Write-Host "   Archive : $ZipPath ($ZipSizeMiB MiB)"
    Write-Host "   Manifest: $ShaFile"
    Write-Host "   Zip SHA : $ZipHash"
    Write-Host "   DLL SHA : $DllHash"
    Write-Host "   Installs: Direct Steam (extract Data\ to game root) | Local MO2 Manual Archive"
    Write-Host "============================================================================" -ForegroundColor Green
}
finally {
    Pop-Location
}
