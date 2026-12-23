# Rebuild desk-bot-c3 (non-voice) from source inside the full xiaozhi-esp32 tree.
# This backup's src/ is a COPY for safekeeping; the actual build happens in the
# main repo. Adjust $Repo if the repo lives elsewhere.
param(
    [string]$Repo = "C:\xiaozhi-esp32"
)
$ErrorActionPreference = "Stop"
& 'C:\Espressif\frameworks\esp-idf-v6.1\export.ps1' | Out-Null
# C3 is RISC-V -> riscv32 toolchain on PATH:
$env:PATH = "C:\Users\jiang\.espressif\tools\riscv32-esp-elf\esp-15.2.0_20251204\riscv32-esp-elf\bin;" + $env:PATH
Set-Location $Repo
python scripts/build.py desk-bot-c3 --name desk-bot-c3 --wake-word disabled
Write-Host "=== C3 BUILD EXIT $LASTEXITCODE ===" -ForegroundColor Green
# Fresh bins land in $Repo\build\  (xiaozhi.bin, bootloader/, partition_table/, ...)
