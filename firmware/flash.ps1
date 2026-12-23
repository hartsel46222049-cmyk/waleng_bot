# ============================================================================
# desk-bot-c3 (non-voice) one-click reflash
# Flashes the prebuilt binaries in THIS folder to an ESP32-C3 over USB.
# No source build or ESP-IDF project needed -- only esptool.
#
# The C3's USB-JTAG re-enumerates to a new COM number after each reset, so this
# script AUTO-DETECTS the Espressif port (VID 303A) by default. Override only if
# you have several ESP devices plugged in:   .\flash.ps1 -Port COM7
# ============================================================================
param(
    [string]$Port = "",          # empty = auto-detect
    [int]$Baud = 921600
)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

# --- auto-detect the ESP serial port if none given --------------------------
# The ESP32-C3 native USB-JTAG re-enumerates after every reset, so the COM
# number keeps changing. The HKLM SERIALCOMM registry is the reliable source
# (Win32_PnPEntity enumeration is flaky). The native USB serial shows up as
# \Device\USBSER### ; USB-UART bridges show as VCP/CP210x/CH340 etc.
if ([string]::IsNullOrWhiteSpace($Port)) {
    $cands = @()
    # Primary: present Espressif USB device (VID_303A). Retry a few times because
    # a brown-out / boot-looping board keeps dropping & re-enumerating its USB.
    for ($i = 0; $i -lt 30 -and $cands.Count -eq 0; $i++) {
        foreach ($d in (Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
                        Where-Object { $_.InstanceId -match 'VID_303A' })) {
            $m = [regex]::Match([string]$d.FriendlyName, 'COM\d+')
            if ($m.Success) { $cands += $m.Value }
        }
        if ($cands.Count -eq 0) { Start-Sleep -Milliseconds 400 }
    }
    # Fallback: SERIALCOMM registry (USB CDC / UART bridges).
    if ($cands.Count -eq 0) {
        $sc = Get-ItemProperty 'HKLM:\HARDWARE\DEVICEMAP\SERIALCOMM' -ErrorAction SilentlyContinue
        if ($sc) {
            foreach ($p in $sc.PSObject.Properties) {
                if ($p.Name -match 'USBSER|VCP|CP210|CH34|Silab|usbser') { $cands += $p.Value }
            }
        }
    }
    $cands = @($cands | Select-Object -Unique)   # keep as array (1 item must not unwrap to a string)
    if ($cands.Count -eq 0) {
        Write-Host "No USB serial (ESP) port found. Is the board plugged in?" -ForegroundColor Red
        Write-Host "Known COM ports:" -ForegroundColor Yellow
        if ($sc) { $sc.PSObject.Properties | Where-Object { $_.Name -like '\Device\*' } |
            ForEach-Object { "  $($_.Value)  <- $($_.Name)" } }
        exit 1
    }
    elseif ($cands.Count -gt 1) {
        Write-Host "Multiple USB serial ports found: $($cands -join ', ')" -ForegroundColor Yellow
        Write-Host "Pick one explicitly, e.g.  .\flash.ps1 -Port $($cands[0])" -ForegroundColor Yellow
        exit 1
    }
    $Port = $cands[0]
    Write-Host "Auto-detected ESP on $Port" -ForegroundColor DarkCyan
}

# Bring esptool onto PATH via the installed ESP-IDF (adjust if IDF moved).
$idfExport = 'C:\Espressif\frameworks\esp-idf-v6.1\export.ps1'
if (Test-Path $idfExport) { & $idfExport | Out-Null }

Write-Host "Flashing desk-bot-c3 to $Port @ $Baud baud..." -ForegroundColor Cyan

# Chip + flash settings captured from the original build (flasher_args.json):
#   chip esp32c3 | dio | 80m | 4MB
python -m esptool --chip esp32c3 -p $Port -b $Baud `
    --before default-reset --after hard-reset write-flash `
    --flash-mode dio --flash-freq 80m --flash-size 4MB `
    0x0      bootloader.bin `
    0x8000   partition-table.bin `
    0xd000   ota_data_initial.bin `
    0x10000  xiaozhi.bin `
    0x300000 generated_assets.bin

Write-Host "=== FLASH EXIT $LASTEXITCODE ===" -ForegroundColor Green
