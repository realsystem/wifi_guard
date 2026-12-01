# Build (and optionally flash) the Wi-Fi Guard C5 firmware.
#
#   .\tools\build.ps1                 # build
#   .\tools\build.ps1 -Flash COM8     # build, then flash over that port
#   .\tools\build.ps1 -Idf "-C . menuconfig"   # any other idf.py arguments (instead of building)
#
# Two ways it finds ESP-IDF (needs 5.5 or newer: the ESP32-C5 target):
#  1. Your own ESP-IDF install: open an "ESP-IDF PowerShell" (or run export.ps1) so that `idf.py` is on the PATH and IDF_PATH
#     is set. The script then just calls idf.py. (UNVERIFIED on the author's PC: the author only used option 2.)
#  2. The author's PC: the ESP-IDF 5.5.6 that ESPHome installed in C:\ESPHome\idf (paths below; update them if ESPHome updates its IDF).
#
# Linux / macOS have no script: `. $IDF_PATH/export.sh; cd firmware/wifi_guard_c5; idf.py set-target esp32c5; idf.py build; idf.py -p <port> flash`.
#
# One-time prerequisite for option 2 (RISC-V toolchain for the ESP32-C5; ESPHome only installs Xtensa):
#   $env:IDF_PATH="C:\ESPHome\idf\frameworks\5.5.6"; $env:IDF_TOOLS_PATH="C:\ESPHome\idf"
#   C:\ESPHome\venv312\Scripts\python.exe "$env:IDF_PATH\tools\idf_tools.py" install --targets=esp32c5
# Paths below are the versions found on this PC; update them if ESPHome updates its IDF.

param(
    [string]$Flash = "",
    [string]$Idf = ""
)

# Native tools (idf.py prints harmless "not a git repository" notes on stderr); judge success by exit code.
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot

# Option 1: a normal ESP-IDF environment is already active.
if ($env:IDF_PATH -and (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Push-Location $root
    try {
        if ($Idf -ne "") { & idf.py @($Idf -split " "); return }
        if (-not (Test-Path "sdkconfig")) { & idf.py -C . set-target esp32c5 }
        & idf.py -C . build
        if ($LASTEXITCODE -ne 0) { throw "build failed" }
        if ($Flash -ne "") { & idf.py -C . -p $Flash flash }
    }
    finally { Pop-Location }
    return
}

# Option 2: the ESPHome-installed ESP-IDF on the author's PC.
$idfRoot = "C:\ESPHome\idf"
if (-not (Test-Path "$idfRoot\frameworks")) {
    Write-Error "No ESP-IDF found. Install ESP-IDF 5.5+ and open an ESP-IDF PowerShell (so idf.py is on the PATH), then run this script again."
    exit 1
}

$env:IDF_PATH = "$idfRoot\frameworks\5.5.6"
$env:IDF_TOOLS_PATH = $idfRoot
$env:IDF_PYTHON_ENV_PATH = "$idfRoot\penvs\5.5.6"
$env:ESP_ROM_ELF_DIR = "$idfRoot\tools\esp-rom-elfs\20260528"  # only used for the debugger init file
$env:PATH = "$idfRoot\tools\cmake\3.30.2\bin;$idfRoot\tools\ninja\1.12.1;" +
            "$idfRoot\tools\riscv32-esp-elf\esp-14.2.0_20260121\riscv32-esp-elf\bin;" +
            "$idfRoot\tools\idf-exe\1.0.3;" + $env:PATH

$py = "$idfRoot\penvs\5.5.6\Scripts\python.exe"
$idfpy = "$env:IDF_PATH\tools\idf.py"

Push-Location $root
try {
    if ($Idf -ne "") {
        & $py $idfpy @($Idf -split " ")
        return
    }
    if (-not (Test-Path "sdkconfig")) {
        & $py $idfpy -C . set-target esp32c5
    }
    & $py $idfpy -C . build
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
    if ($Flash -ne "") {
        # esptool from the ESPHome venv; the board's flash is 4 MB.
        & "C:\ESPHome\venv312\Scripts\python.exe" -m esptool --chip esp32c5 -p $Flash -b 460800 `
            --before default_reset --after hard_reset write_flash --flash_mode dio --flash_size 4MB `
            --flash_freq 80m 0x2000 build\bootloader\bootloader.bin 0x8000 build\partition_table\partition-table.bin `
            0x10000 build\wifi_guard_c5.bin
    }
}
finally {
    Pop-Location
}
