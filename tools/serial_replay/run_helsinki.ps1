# Live desk simulation: "normal sail in Helsinki waters", real FMI weather for the simulated position, time = now.
#   .\tools\serial_replay\run_helsinki.ps1                 build + flash the replaywx image (COM8), stream helsinki_sail 3 times
#   .\tools\serial_replay\run_helsinki.ps1 -NoFlash        image already on the board
#   .\tools\serial_replay\run_helsinki.ps1 -NoFlash -Loop 6 -Log C:\temp\sim.log
# What happens: the board (sdkconfig.replaywx, build-replaywx\) gets the N2K frames of helsinki_sail over the console
# UART at real time (Speed 1); every absolute time in them is rebased to the current UTC at start (stream.py
# --time-now), so the status bar shows the real time. The weather service fetches over the router saved in the board's
# NVS (weather on, every 30 min) for the simulated BEST position. One pass is 4.35 h and closes on itself.
# Stop: Ctrl+C in this window (the board falls back to the text console after 5 s).
# Restore the normal firmware: .\tools\build.ps1 -Flash -Port COM8   (or: idf.py -p COM8 flash from the normal build dir)
param(
    [string]$Port = "COM8",
    [int]$Loop = 3,              # passes of 4.35 h each
    [switch]$NoFlash,
    [string]$Log = (Join-Path $env:TEMP "helsinki_sim.log")
)
$ErrorActionPreference = "Stop"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
Set-Location $root

if (-not $NoFlash) {
    Write-Host "Building and flashing the replaywx image to $Port ..."
    & (Join-Path $PSScriptRoot "build.ps1") -Wx -Flash -Port $Port
    if ($LASTEXITCODE -ne 0) { Write-Error "build/flash failed"; exit 1 }
}
$file = Join-Path $root "tools\scenarios\out\helsinki_sail.candump"
if (-not (Test-Path $file)) {
    Write-Host "Generating helsinki_sail (about 30 s) ..."
    & "$env:USERPROFILE\scoop\apps\python313\current\python.exe" (Join-Path $root "tools\scenarios\gen_scenarios.py") --only helsinki_sail
}
Write-Host ""
Write-Host "Starting the simulation on $Port, $Loop pass(es) of helsinki_sail at 1x, time = now. Log: $Log"
Write-Host "STOP: Ctrl+C.   RESTORE the normal firmware: .\tools\build.ps1 -Flash -Port $Port"
Write-Host ""
& (Join-Path $PSScriptRoot "run.ps1") helsinki_sail -Port $Port -Speed 1 -TimeNow -Loop $Loop *>&1 | ForEach-Object { $t = "$_"; $t; Add-Content -Path $Log -Value $t -Encoding UTF8 }   # UTF-8 log (Tee-Object would write UTF-16)
exit $LASTEXITCODE
