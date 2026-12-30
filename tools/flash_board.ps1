param(
    [Parameter(Mandatory = $true)][string]$Port,
    [string]$BuildDir = 'build'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dir = Join-Path $root $BuildDir
if (!(Test-Path "$dir/flash_args")) { throw 'Build the firmware first.' }
if ($Port -notin [System.IO.Ports.SerialPort]::GetPortNames()) { throw "Port $Port is not connected." }
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue
. 'C:/Espressif/tools/Microsoft.v6.1.1.PowerShell_profile.ps1'
Push-Location $dir
try {
    # Explicit chip and port; esptool checks identity. Never use --force.
    python -m esptool --chip esp32s31 -p $Port -b 460800 --before default-reset --after hard-reset write-flash '@flash_args'
    if ($LASTEXITCODE) { throw 'Flash failed' }
} finally { Pop-Location }
