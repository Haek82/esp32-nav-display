# Build / flash the replay firmware (CONFIG_ND_REPLAY=y) into build-replay\, or the normal one into build-norep\.
#   .\tools\serial_replay\build.ps1                       build the replay firmware
#   .\tools\serial_replay\build.ps1 -Flash -Port COM8     build and flash it
#   .\tools\serial_replay\build.ps1 -Normal               build WITHOUT replay (warning check)
#   .\tools\serial_replay\build.ps1 -Wx [-Flash]          live-simulation image with weather (sdkconfig.replaywx, build-replaywx\)
# The generated sdkconfig lives in the build dir, the shared root sdkconfig is never touched.
param([switch]$Flash, [string]$Port = "COM8", [switch]$Normal, [switch]$Wx, [switch]$Clean)
$ErrorActionPreference = "Continue"
Set-Location (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent)
. C:\Espressif\tools\Microsoft.v5.5.4.PowerShell_profile.ps1
if ($env:IDF_PATH -notmatch '5\.5') { Write-Error "Wrong ESP-IDF active: $env:IDF_PATH"; exit 1 }
if (-not (Get-Command xtensa-esp32s3-elf-gcc -ErrorAction SilentlyContinue)) {
    $xt = Get-ChildItem "C:\Espressif\tools\tools\xtensa-esp-elf\esp-14*\xtensa-esp-elf\bin" | Select-Object -First 1
    $env:PATH = "$($xt.FullName);$env:PATH"
}
$bd = if ($Normal) { "build-norep" } elseif ($Wx) { "build-replaywx" } else { "build-replay" }
if ($Clean) { Remove-Item -Recurse -Force $bd -ErrorAction SilentlyContinue }
$defs = if ($Normal) { "sdkconfig.defaults" } elseif ($Wx) { "sdkconfig.defaults;sdkconfig.replaywx" } else { "sdkconfig.defaults;sdkconfig.replay" }
$extra = @(); if ($env:SR_CFLAGS) { $extra = @("-D", "CMAKE_C_FLAGS=$env:SR_CFLAGS") }
$a = $extra + @("-B", $bd, "-D", "SDKCONFIG=$bd/sdkconfig", "-D", "SDKCONFIG_DEFAULTS=$defs")
if (-not (Test-Path "$bd\config\sdkconfig.h")) { idf.py @a set-target esp32s3; if ($LASTEXITCODE -ne 0) { exit 1 } }
if ($Flash -and -not $Normal) { idf.py @a -p $Port flash } else { idf.py @a build }
exit $LASTEXITCODE
