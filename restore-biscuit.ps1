# Put the stock Biscuit node firmware (the full backup taken earlier) back on the XIAO, and start it.
# To go back to the bridge (needed to reflash the keychain): .\flash-xiao.ps1
param([string]$port = "COM6", [switch]$All, [switch]$Stock)
# The settings area (0x9000-0xDFFF: device name, paired phones) is left alone unless -All is given.
$bak = "$PSScriptRoot\backups\xiao-biscuit-node-2026-12-18.bin"
if ($All) { $parts = @("0x0", $bak) } else {
  $tmp = Join-Path $env:TEMP "biscuit-parts"; New-Item -ItemType Directory -Force $tmp | Out-Null
  python -c "import sys;d=open(sys.argv[1],'rb').read();open(sys.argv[2]+'/a.bin','wb').write(d[:0x9000]);open(sys.argv[2]+'/b.bin','wb').write(d[0xe000:0x400000])" $bak $tmp
  $parts = @("0x0", "$tmp\a.bin", "0xe000", "$tmp\b.bin")
}
python -m esptool --chip esp32c5 --port $port --baud 921600 --before default-reset --after no-reset write-flash @parts | Select-Object -Last 3
# Unless -Stock is given, the application is then replaced by the copy that announces phone connect/disconnect
# on the UART pin for the keychain (made by patch-biscuit.py).
if (-not $Stock) {
  Start-Sleep 2
  python -m esptool --chip esp32c5 --port $port --baud 921600 --before default-reset --after no-reset write-flash 0x10000 "$PSScriptRoot\backups\biscuit-app0-patched.bin" | Select-Object -Last 3
}
Start-Sleep 2
python -m esptool --chip esp32c5 --port $port --before default-reset --after watchdog-reset chip-id | Select-Object -Last 1
