param(
    [string]$BuildDir = "build\win64-Release",
    [switch]$RunMemoryBench,
    [int]$IdleSeconds = 60
)

$ErrorActionPreference = "Stop"

Write-Host "[FlashAsk] Running C++ automated unit & UI tests..." -ForegroundColor Cyan
ctest --test-dir $BuildDir --output-on-failure

if ($RunMemoryBench) {
    $exe = Join-Path $BuildDir "FlashAsk.exe"
    if (-not (Test-Path $exe)) {
        $exe = Join-Path $BuildDir "Release\FlashAsk.exe"
    }
    if (-not (Test-Path $exe)) {
        throw "FlashAsk.exe not found. Run .\build.ps1 first."
    }

    Write-Host "[FlashAsk] Launching minimized for idle memory & CPU benchmark ($IdleSeconds s)..." -ForegroundColor Cyan
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $proc = Start-Process -FilePath $exe -ArgumentList "--minimized" -PassThru
    Start-Sleep -Milliseconds 500
    $sw.Stop()

    $cpuStart = $proc.TotalProcessorTime.TotalSeconds
    Start-Sleep -Seconds $IdleSeconds
    $proc.Refresh()
    $cpuEnd = $proc.TotalProcessorTime.TotalSeconds
    $cpuAvgPct = [math]::Round((($cpuEnd - $cpuStart) / $IdleSeconds) * 100.0, 3)

    $wsMB = [math]::Round($proc.WorkingSet64 / 1MB, 2)
    $privMB = [math]::Round($proc.PrivateMemorySize64 / 1MB, 2)

    Write-Host "=== Windows Runtime Benchmark Result ===" -ForegroundColor Green
    Write-Host "OS: $((Get-CimInstance Win32_OperatingSystem).Caption) $((Get-CimInstance Win32_OperatingSystem).Version)"
    Write-Host "Startup + Init wait: $($sw.ElapsedMilliseconds) ms"
    Write-Host "Idle Working Set:    $wsMB MB"
    Write-Host "Idle Private Bytes:  $privMB MB"
    Write-Host "Avg CPU ($IdleSeconds s):     $cpuAvgPct %"

    Stop-Process -Id $proc.Id -Force
}
