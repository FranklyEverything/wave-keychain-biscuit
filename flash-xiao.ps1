# Flash a XIAO project and actually start it.
# A plain hard reset over the C5's native USB can leave it in ROM download mode, so finish with a watchdog reset.
param([string]$proj = "xiao-bridge", [string]$port = "COM6")
$r = $PSScriptRoot
$env:PLATFORMIO_CORE_DIR = "$r\tools\pio-home"
Push-Location "$r\$proj"
& "$r\tools\pioenv\Scripts\pio.exe" run -t upload --upload-port $port | Select-Object -Last 2
Pop-Location
Start-Sleep 2
python -m esptool --chip esp32c5 --port $port --before default-reset --after watchdog-reset chip-id | Select-Object -Last 1
Start-Sleep 4
