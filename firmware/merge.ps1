# Combine the per-offset bins into ONE image (merged-firmware.bin) that can be
# flashed at 0x0 in a single shot, or handed to a factory flashing tool.
# Re-run this only if you replace the individual bins.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$idfExport = 'C:\Espressif\frameworks\esp-idf-v6.1\export.ps1'
if (Test-Path $idfExport) { & $idfExport | Out-Null }
python -m esptool --chip esp32c3 merge-bin -o merged-firmware.bin `
    --flash-mode dio --flash-freq 80m --flash-size 4MB `
    0x0      bootloader.bin `
    0x8000   partition-table.bin `
    0xd000   ota_data_initial.bin `
    0x10000  xiaozhi.bin `
    0x300000 generated_assets.bin
Write-Host "=== MERGE EXIT $LASTEXITCODE ===" -ForegroundColor Green
