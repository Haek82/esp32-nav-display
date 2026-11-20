# T42a: build replay.exe, replay every scenario through the firmware logic, verify against the truth files.
# usage: powershell -File tools\replay\run_all.ps1 [-Scenario name] [-Dir path\to\scenarios\out] []
#   gnss_second_source runs with --g9 (two GNSS receivers) plus a target-config run asserting G9 stays inactive
param(
    [string]$Dir = "$PSScriptRoot\..\scenarios\out",
    [string]$Scenario = "",
    [switch]$Quiet,
    [string]$Python = "$env:USERPROFILE\scoop\apps\python313\current\python.exe"
)
$ErrorActionPreference = "Stop"
$Dir = (Resolve-Path $Dir).Path
$outDir = "$PSScriptRoot\out"
New-Item -ItemType Directory -Force $outDir | Out-Null

if (-not (Test-Path "$Dir\normal_sail.candump")) {
    Write-Host "scenarios missing, generating"
    & $Python "$PSScriptRoot\..\scenarios\gen_scenarios.py"
}
& "$PSScriptRoot\build.ps1"

$names = Get-ChildItem "$Dir\*.candump" | ForEach-Object { $_.BaseName } | Where-Object { $_ -ne "helsinki_sail" }   # live desk simulation, not a test
if ($Scenario) { $names = $names | Where-Object { $_ -eq $Scenario } }
$rows = @(); $anyFail = $false
function Run-One($name, $extra, $label) {
    $tl = "$outDir\$label.json"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    & "$PSScriptRoot\replay.exe" "$Dir\$name.candump" "$Dir\$name.truth.json" $tl @extra
    if ($LASTEXITCODE -ne 0) { throw "replay failed for $name" }
    $sw.Stop()
    $out = & $Python "$PSScriptRoot\verify.py" "$Dir\$name.truth.json" $tl
    $rc = $LASTEXITCODE
    if (-not $Quiet) { $out | Out-Host }
    $res = ($out | Where-Object { $_ -like "RESULT*" } | Select-Object -Last 1) -split ' '
    return [pscustomobject]@{
        Scenario = $label
        Result   = if ($rc -eq 0) { "PASS" } else { "FAIL" }
        Pass     = ($res[3] -replace 'pass=', '')
        Fail     = ($res[4] -replace 'fail=', '')
        Advisory = ($res[5] -replace 'advisory=', '')
        Skip     = ($res[6] -replace 'skip=', '')
        Seconds  = [math]::Round($sw.Elapsed.TotalSeconds, 1)
    }
}
foreach ($n in $names) {
    if ($n -eq "gnss_second_source") {
        # boat with two GNSS receivers: G9 enabled and fed
        $r = Run-One $n @("--g9") $n
    } else { $r = Run-One $n @() $n }
    $rows += $r
    if ($r.Result -eq "FAIL") { $anyFail = $true }
}
if ($names -contains "gnss_second_source") {
    # target configuration (no G9): G9 must never activate, state stays TRUSTED
    $r = Run-One "gnss_second_source" @() "gnss_second_source(target cfg)"
    $rows += $r
    if ($r.Result -eq "FAIL") { $anyFail = $true }
}
Write-Host ""
Write-Host "=== Summary ==="
$rows | Format-Table -AutoSize | Out-Host
$nf = @($rows | Where-Object { $_.Result -eq "FAIL" -and $true }).Count
Write-Host ("{0} scenarios, {1} failed" -f @($rows | Where-Object { $true }).Count, $nf)
if ($anyFail) { exit 1 }
exit 0
