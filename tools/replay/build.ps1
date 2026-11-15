# Builds tools/replay/replay.exe against all pure host sources (same lists as test/host).
$ErrorActionPreference = "Stop"
$env:PATH = "$env:USERPROFILE\scoop\apps\gcc\current\bin;$env:PATH"
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$comps = "common","navmath","n2k","boatdata","settings","navcore","ais","alarm","monitor","victron","engine"
$srcs = @("$root\test\host\nd_port_host.c"); $incs = @("$root\test\host")
foreach ($c in $comps) {
    $f = "$root\components\$c\host_sources.cmake"
    $dir = Split-Path $f
    $txt = Get-Content $f -Raw
    $m = [regex]::Match($txt, 'set\(HOST_SOURCES([^)]*)\)')
    foreach ($s in ($m.Groups[1].Value -split '\s+' | Where-Object { $_ -like '*.c' })) { $srcs += (Join-Path $dir $s) }
    $m = [regex]::Match($txt, 'set\(HOST_INCLUDES([^)]*)\)')
    foreach ($s in ($m.Groups[1].Value -split '\s+' | Where-Object { $_ })) { $incs += (Join-Path $dir $s) }
}
$iargs = $incs | ForEach-Object { "-I$_" }
& gcc -std=c11 -O2 -Wall -Wextra @iargs "$PSScriptRoot\replay.c" @srcs -lm -o "$PSScriptRoot\replay.exe"
if ($LASTEXITCODE -ne 0) { throw "compile failed" }
Write-Host "built $PSScriptRoot\replay.exe"
