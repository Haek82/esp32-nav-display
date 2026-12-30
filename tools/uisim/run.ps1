# Builds (incrementally) and runs uisim, the PC renderer of the UI. Windows PowerShell 5.1.
# Usage: powershell -ExecutionPolicy Bypass -File tools/uisim/run.ps1 [uisim arguments]   (--help for the list)
# Relative output files (shot, dump) are written to the current directory.

$src   = $PSScriptRoot
$build = Join-Path $src 'build'

$env:Path = "$env:USERPROFILE\scoop\apps\gcc\current\bin;" +
            "C:\Espressif\tools\cmake\3.30.2\bin;" +
            "C:\Espressif\tools\ninja\1.12.1;" + $env:Path

foreach ($tool in 'cmake', 'ninja', 'gcc') {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        Write-Host "ERROR: '$tool' not found on PATH" -ForegroundColor Red
        exit 1
    }
}

if (-not (Test-Path (Join-Path $build 'build.ninja'))) {
    & cmake -S $src -B $build -G Ninja -DCMAKE_C_COMPILER=gcc | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host "FAILED: configure" -ForegroundColor Red; exit 1 }
}

$log = & cmake --build $build
if ($LASTEXITCODE -ne 0) {
    $log | Out-Host
    Write-Host "FAILED: build" -ForegroundColor Red
    exit 1
}
if ($log -match 'warning:') { $log | Out-Host }

& (Join-Path $build 'uisim.exe') @args
exit $LASTEXITCODE
