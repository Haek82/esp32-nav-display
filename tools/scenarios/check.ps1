# T28: compile the decode checker against the committed codec and run it on every
# scenario file, then compare decoded values with the truth files.
# usage: powershell -File tools/scenarios/check.ps1 [-Dir out] [-Python path]
param(
    [string]$Dir = "$PSScriptRoot\out",
    [string]$Python = "$env:USERPROFILE\scoop\apps\python313\current\python.exe"
)
$ErrorActionPreference = "Stop"
$env:PATH = "$env:USERPROFILE\scoop\apps\gcc\current\bin;$env:PATH"
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$exe = "$PSScriptRoot\check_decode.exe"
$src = @("$root\components\n2k\codec\src\n2k_frame.c", "$root\components\n2k\codec\src\n2k_fastpacket.c",
         "$root\components\n2k\codec\src\n2k_name.c", "$root\components\n2k\codec\src\n2k_pgn.c")
& gcc -std=c11 -O2 -Wall -Wextra "-I$root\components\n2k\codec\include" "-I$root\components\common\include" `
    "$PSScriptRoot\check_decode.c" $src -lm -o $exe
if ($LASTEXITCODE -ne 0) { throw "compile failed" }
$fail = 0
# helsinki_sail is the live desk simulation (tools\serial_replay\run_helsinki.ps1), 70+ MB by design: not part of the checks
foreach ($f in Get-ChildItem "$Dir\*.candump" | Where-Object { $_.BaseName -ne "helsinki_sail" }) {
    $name = $f.BaseName
    $csv = "$Dir\$name.samples.csv"
    Write-Host "=== $name ($([math]::Round($f.Length/1MB,1)) MB)"
    & $exe $f.FullName $csv | Out-Host
    $rc = $LASTEXITCODE
    $truth = "$Dir\$name.truth.json"
    if (Test-Path $truth) {
        & $Python "$PSScriptRoot\verify_truth.py" $truth $csv | Out-Host
        if ($LASTEXITCODE -ne 0) { $rc = 1 }
    }
    Remove-Item $csv -ErrorAction SilentlyContinue
    if ($f.Length -gt 20MB) { Write-Host "TOO LARGE"; $rc = 1 }
    if ($rc -ne 0) { Write-Host "FAIL: $name"; $fail++ } else { Write-Host "PASS: $name" }
}
if ($fail) { exit 1 }
