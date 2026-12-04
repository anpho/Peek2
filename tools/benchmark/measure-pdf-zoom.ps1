param(
    [string]$LogPath = (Join-Path $env:TEMP 'Peek.Native.trace.log'),
    [double]$BaselineMs = 500,
    [double]$TargetMs = 5
)

# Measures the UI-thread latency of Ctrl+wheel zooming from the diagnostic trace.
#
# Usage:
#   1. Build Peek2.UI.exe.
#   2. Start it with PEEK_TRACE=1 (for example: $env:PEEK_TRACE='1'; .\Peek2.UI.exe).
#   3. Preview a multi-page PDF and zoom with Ctrl+wheel for a few seconds.
#   4. Run this script. It reads every "wheel ... ctrl=1 ... ui_elapsed=Nms" line.
#
# "ui_elapsed" is the time spent in the wheel message handler on the UI thread.
# Rendering now happens on a worker thread, so this value stays small even when the
# high-resolution render takes hundreds of milliseconds.

if (-not (Test-Path -LiteralPath $LogPath)) {
    Write-Error "Trace log not found: $LogPath"
    exit 1
}

$samples = @(
    Get-Content -LiteralPath $LogPath |
        Where-Object { $_ -match 'wheel .*ctrl=1 .*handled=1 .*ui_elapsed=(\d+)ms' } |
        ForEach-Object { [double]$Matches[1] }
)

if ($samples.Count -eq 0) {
    Write-Error 'No Ctrl+wheel samples found. Set PEEK_TRACE=1 and zoom a PDF first.'
    exit 1
}

$sorted = @($samples | Sort-Object)
$average = ($samples | Measure-Object -Average).Average
$median = $sorted[[int][math]::Floor(($sorted.Count - 1) / 2)]
$p95Index = [math]::Min($sorted.Count - 1, [int][math]::Ceiling($sorted.Count * 0.95) - 1)
$p95 = $sorted[$p95Index]
$maximum = $sorted[$sorted.Count - 1]

[pscustomobject]@{
    Samples = $samples.Count
    AverageMs = [math]::Round($average, 2)
    MedianMs = [math]::Round($median, 2)
    P95Ms = [math]::Round($p95, 2)
    MaxMs = [math]::Round($maximum, 2)
    BaselineMs = $BaselineMs
    AverageSpeedup = [math]::Round($BaselineMs / $average, 1)
    P95Speedup = [math]::Round($BaselineMs / $p95, 1)
} | Format-List

if ($p95 -le $TargetMs) {
    Write-Host "PASS: p95 UI latency $p95 ms is at or below the $TargetMs ms target." -ForegroundColor Green
} else {
    Write-Host "CHECK: p95 UI latency $p95 ms is above the $TargetMs ms target." -ForegroundColor Yellow
}
