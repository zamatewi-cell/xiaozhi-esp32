# Local build helper for the gec-esp32s3-board (xiaozhi-esp32 workspace).
# Activates the EIM-installed ESP-IDF v5.5.5 environment and runs idf.py build.
# Usage: powershell -File build_local.ps1 [idf.py args, default: build]
param([string]$IdfArgs = "build")

$ErrorActionPreference = "Continue"
. C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1 *> $null
Set-Location $PSScriptRoot

$expr = "idf.py $IdfArgs"
Invoke-Expression $expr
Write-Output "BUILD_EXIT=$LASTEXITCODE"
