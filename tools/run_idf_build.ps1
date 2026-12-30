param([string]$BuildDir = "build")
$ErrorActionPreference = "Stop"
# ESP-IDF refuses to run when started from an MSYS/Git Bash shell.
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue
. 'C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1'
Set-Location (Split-Path -Parent $PSScriptRoot)
idf.py -B $BuildDir build
exit $LASTEXITCODE
