param(
    [string]$Path = "out\stress-reports",
    [string]$OutMarkdown = ""
)

$ErrorActionPreference = "Stop"

function Get-Percentile {
    param(
        [double[]]$Sorted,
        [double]$Pct
    )
    if ($null -eq $Sorted -or $Sorted.Count -eq 0) {
        return 0.0
    }
    if ($Sorted.Count -eq 1) {
        return $Sorted[0]
    }
    $idx = [int][Math]::Round(($Sorted.Count - 1) * $Pct)
    $idx = [Math]::Max(0, [Math]::Min($Sorted.Count - 1, $idx))
    return $Sorted[$idx]
}

$RepoRoot = Split-Path -Parent $PSScriptRoot
$TargetPath = if ([System.IO.Path]::IsPathRooted($Path)) { $Path } else { Join-Path $RepoRoot $Path }

if (-not (Test-Path -LiteralPath $TargetPath)) {
    throw "Telemetry path not found: '$TargetPath'."
}

$csvFiles = @()
if (Test-Path -LiteralPath $TargetPath -PathType Container) {
    $csvFiles = @(Get-ChildItem -LiteralPath $TargetPath -Filter "*.csv" -File | Sort-Object LastWriteTime)
    if ([string]::IsNullOrWhiteSpace($OutMarkdown)) {
        $OutMarkdown = Join-Path $TargetPath "STRESS_SUMMARY.md"
    }
} else {
    $csvFiles = @(Get-Item -LiteralPath $TargetPath)
    if ([string]::IsNullOrWhiteSpace($OutMarkdown)) {
        $OutMarkdown = [System.IO.Path]::ChangeExtension($TargetPath, ".summary.md")
    }
}

if ($csvFiles.Count -eq 0) {
    Write-Host "No stress telemetry CSV files found under '$TargetPath'." -ForegroundColor Yellow
    exit 0
}

$results = @()
foreach ($file in $csvFiles) {
    $rows = @(Import-Csv -LiteralPath $file.FullName)
    if ($rows.Count -eq 0 -or -not ($rows[0].PSObject.Properties.Name -contains "elapsed_s")) {
        continue
    }

    $vram = @($rows | ForEach-Object { [double]$_.vram_used_mib } | Sort-Object)
    $ws = @($rows | ForEach-Object { [double]$_.working_set_mib } | Sort-Object)
    $p50 = @($rows | ForEach-Object { [double]$_.present_p50_ms } | Sort-Object)
    $p99 = @($rows | ForEach-Object { [double]$_.present_p99_ms } | Sort-Object)
    $task = @($rows | ForEach-Object { [double]$_.task_avg_us } | Sort-Object)

    $elapsedSec = [double]$rows[-1].elapsed_s
    $durMin = [Math]::Round($elapsedSec / 60.0, 2)
    $tier = [string]$rows[0].tier_tag
    $budgetMib = [double]$rows[-1].vram_budget_mib
    $vramMed = [Math]::Round((Get-Percentile $vram 0.50), 1)
    $vramPeak = [Math]::Round($vram[-1], 1)
    $vramPct = if ($budgetMib -gt 0.0) { [Math]::Round(($vramPeak / $budgetMib) * 100.0, 1) } else { 0.0 }
    $wsMed = [Math]::Round((Get-Percentile $ws 0.50), 1)
    $wsPeak = [Math]::Round($ws[-1], 1)

    $p50Med = [Math]::Round((Get-Percentile $p50 0.50), 2)
    $fpsMed = if ($p50Med -gt 0.01) { [Math]::Round(1000.0 / $p50Med, 1) } else { 0.0 }
    $p99Med = [Math]::Round((Get-Percentile $p99 0.50), 2)
    $p99Peak = [Math]::Round($p99[-1], 2)

    $taskMed = [Math]::Round((Get-Percentile $task 0.50), 0)
    $taskP95 = [Math]::Round((Get-Percentile $task 0.95), 0)
    $taskMax = [Math]::Round($task[-1], 0)

    $dropped = ($rows | ForEach-Object { [int]$_.dropped_frames } | Measure-Object -Maximum).Maximum
    $underruns = ($rows | ForEach-Object { [int]$_.wasapi_underruns } | Measure-Object -Maximum).Maximum
    $qMax = ($rows | ForEach-Object { [int]$_.encoder_q_depth } | Measure-Object -Maximum).Maximum
    $hwMft = [int]$rows[-1].hw_mft

    $normalCount = @($rows | Where-Object { $_.pressure_tier -eq "NORMAL" }).Count
    $elevCount = @($rows | Where-Object { $_.pressure_tier -eq "ELEVATED" }).Count
    $critCount = @($rows | Where-Object { $_.pressure_tier -eq "CRITICAL" }).Count
    $normalPct = [Math]::Round(($normalCount * 100.0) / $rows.Count, 1)

    $verdict = "PASS"
    if ($dropped -gt 0 -or $underruns -gt 0 -or $vramPct -ge 95.0) {
        $verdict = "FAIL"
    } elseif ($taskP95 -ge 1000.0 -or $vramPct -ge 85.0 -or $normalPct -lt 95.0) {
        $verdict = "WARN"
    }

    $results += [pscustomobject]@{
        File       = $file.Name
        Tier       = $tier
        Samples    = $rows.Count
        Duration   = ("{0:F1}m" -f $durMin)
        VramMed    = $vramMed
        VramPeak   = $vramPeak
        BudgetMib  = [Math]::Round($budgetMib, 1)
        VramPct    = $vramPct
        WsPeak     = $wsPeak
        PresentMed = $p50Med
        FpsMed     = $fpsMed
        PresentP99 = $p99Med
        TaskMedUs  = $taskMed
        TaskP95Us  = $taskP95
        TaskMaxUs  = $taskMax
        Dropped    = $dropped
        Underruns  = $underruns
        EncQMax    = $qMax
        HwMft      = $hwMft
        NormalPct  = $normalPct
        ElevCount  = $elevCount
        CritCount  = $critCount
        Verdict    = $verdict
    }
}

Write-Host "============================================================================" -ForegroundColor Cyan
Write-Host " Skyrim Cinema - Stress Telemetry Analyzer ($($results.Count) session(s))" -ForegroundColor Cyan
Write-Host "============================================================================" -ForegroundColor Cyan
$results | Format-Table -Property File, Tier, Duration, @{n='VRAM(Peak/Bud)';e={"$($_.VramPeak)/$($_.BudgetMib) ($($_.VramPct)%)"}}, @{n='p50(FPS)';e={"$($_.PresentMed)ms ($($_.FpsMed))"}}, @{n='Task(Med/p95)';e={"$($_.TaskMedUs)/$($_.TaskP95Us)us"}}, Dropped, Underruns, @{n='GovNormal%';e={"$($_.NormalPct)%"}}, Verdict -AutoSize

$mdLines = New-Object System.Collections.Generic.List[string]
$mdLines.Add("# Skyrim Cinema — Stress Telemetry Scorecard")
$mdLines.Add("")
$mdLines.Add(("Generated: {0} | Target: ``{1}``" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"), $TargetPath))
$mdLines.Add("")
$mdLines.Add("| Session CSV | Tier | Duration | Samples | VRAM Med / Peak (Budget %) | WS Peak | Present p50 (FPS) | Present p99 Med | SKSE Task Med / p95 / Max | Dropped / Underruns | Governor NORMAL % | Verdict |")
$mdLines.Add("| --- | --- | ---: | ---: | --- | ---: | --- | ---: | --- | --- | ---: | :---: |")

foreach ($r in $results) {
    $line = "| ``$($r.File)`` | ``$($r.Tier)`` | $($r.Duration) | $($r.Samples) | $($r.VramMed) / $($r.VramPeak) MiB ($($r.VramPct)% of $($r.BudgetMib)) | $($r.WsPeak) MiB | $($r.PresentMed) ms ($($r.FpsMed) FPS) | $($r.PresentP99) ms | $($r.TaskMedUs) / $($r.TaskP95Us) / $($r.TaskMaxUs) us | $($r.Dropped) / $($r.Underruns) | $($r.NormalPct)% ($($r.ElevCount)E/$($r.CritCount)C) | **$($r.Verdict)** |"
    $mdLines.Add($line)
}

$mdDir = Split-Path -Parent $OutMarkdown
if (-not [string]::IsNullOrWhiteSpace($mdDir) -and -not (Test-Path -LiteralPath $mdDir)) {
    New-Item -ItemType Directory -Path $mdDir -Force | Out-Null
}
$utf8NoBom = [System.Text.UTF8Encoding]::new($false)
[System.IO.File]::WriteAllLines($OutMarkdown, $mdLines, $utf8NoBom)
Write-Host "Scorecard saved to: $OutMarkdown" -ForegroundColor Green
