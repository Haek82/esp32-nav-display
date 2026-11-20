# Stop a running live simulation (run_helsinki.ps1 / stream.py) that was started in a hidden or other window.
# The board returns to the text console 5 s after the last frame (its N2K data then goes stale).
# Restore the normal firmware afterwards: .\tools\build.ps1 -Flash -Port COM8
$p = Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -match 'stream\.py|run_helsinki\.ps1' -and $_.ProcessId -ne $PID }
if (-not $p) { Write-Host "no simulation running"; exit 0 }
$p | ForEach-Object { Write-Host "stopping $($_.ProcessId) $($_.Name)"; Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
