# Stream a recorded scenario into the nav display (replay firmware, see components/replay/README.md).
#   .\tools\serial_replay\run.ps1 normal_sail
#   .\tools\serial_replay\run.ps1 gnss_jump_20nm -Speed 10 -Port COM8
#   .\tools\serial_replay\run.ps1 C:\path\any.candump -Duration 120
#   .\tools\serial_replay\run.ps1 helsinki_sail -TimeNow -Loop 3   (absolute times rebased to the current UTC; real time only)
# Scenario files come from tools\scenarios\out (regenerate with tools\scenarios\gen_scenarios.py).
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$Scenario,
    [string]$Port = "COM8",
    [double]$Speed = 1.0,
    [double]$Duration = 0,
    [int]$Baud = 921600,
    [switch]$Quiet,
    [switch]$NoReset,
    [switch]$TimeNow,        # rebase all absolute times (GNSS/system time, AIS UTC) so scenario t=0 is now; needs -Speed 1
    [int]$Loop = 1,          # T41 soak: send the scenario this many times back to back
    [string[]]$Cmd = @()     # T41: text commands before the handshake, e.g. -Cmd "PERF RAW 1","PERF EXER 1"
)
$ErrorActionPreference = "Stop"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$file = if (Test-Path $Scenario) { $Scenario } else { Join-Path $root "tools\scenarios\out\$Scenario.candump" }
if (-not (Test-Path $file)) {
    $py0 = "$env:USERPROFILE\scoop\apps\python313\current\python.exe"
    Write-Host "$file missing: generating scenarios ..."
    $only = @(); if ($Scenario -eq "helsinki_sail") { $only = @("--only", "helsinki_sail") }
    & $py0 (Join-Path $root "tools\scenarios\gen_scenarios.py") @only
}
if (-not (Test-Path $file)) { Write-Error "scenario not found: $file"; exit 1 }

# pyserial lives in the ESP-IDF python venv.
. C:\Espressif\tools\Microsoft.v5.5.4.PowerShell_profile.ps1
$a = @((Join-Path $PSScriptRoot "stream.py"), $file, $Port, "--speed", $Speed, "--baud", $Baud)
if ($Duration -gt 0) { $a += @("--duration", $Duration) }
if ($Quiet) { $a += "--quiet" }
if ($TimeNow) {
    if ([math]::Abs($Speed - 1.0) -gt 1e-9) { Write-Error "-TimeNow needs -Speed 1 (real time)"; exit 1 }
    $a += "--time-now"
}
if (-not $NoReset) { $a += "--reset" }
if ($Loop -gt 1) { $a += @("--loop", $Loop) }
foreach ($c in $Cmd) { $a += @("--cmd", $c) }   # clean boot per run (RTS pulse); -NoReset keeps the running state
python @a
exit $LASTEXITCODE
