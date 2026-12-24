# Makes a private copy of this Driftline folder to work in, so parallel work never collides.
#   tools\newcopy.ps1 -Name bucket        creates ..\driftline-work\bucket and prints its path
param([Parameter(Mandatory)][string]$Name, [switch]$Force)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path (Split-Path -Parent $root) "driftline-work\$Name"
if (Test-Path $dest) {
    if (-not $Force) { Write-Host "$dest already exists (use -Force to start again)"; exit 1 }
    Remove-Item -Recurse -Force $dest
}
robocopy $root $dest /E /XD build build-linux dist scratch .git /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { Write-Host "copy failed"; exit 1 }
New-Item -ItemType Directory -Force "$dest\scratch" | Out-Null
Write-Output $dest
exit 0
