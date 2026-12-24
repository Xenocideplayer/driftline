# Builds Driftline on Windows, runs the tests, and puts a runnable copy in dist\.
#   .\build.ps1 -Package    also makes the packages to hand to other people (see packaging\README.md)
# Set QTDIR to your Qt folder if it is not in the default place.
param([switch]$Package)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$qt = if ($env:QTDIR) { $env:QTDIR } else { "$env:USERPROFILE\Tools\Qt\6.8.3\msvc2022_64" }
if (-not (Test-Path "$qt\bin\Qt6Core.dll")) { throw "Qt not found at $qt. Set the QTDIR environment variable." }

cmake -S $root -B "$root\build" -DCMAKE_PREFIX_PATH="$qt"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build "$root\build" --config Release --parallel
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$env:PATH = "$qt\bin;$env:PATH"
# The tests drive real windows; an invisible display keeps them off the screen and independent of what
# else is happening on the desktop.
$env:QT_QPA_PLATFORM = 'offscreen'
if (-not $env:QT_QPA_FONTDIR) { $env:QT_QPA_FONTDIR = "$env:WINDIR\Fonts" }
& "$root\build\Release\driftline_tests.exe" -silent
$testsFailed = $LASTEXITCODE
Remove-Item Env:QT_QPA_PLATFORM
if ($testsFailed) { throw "Tests failed." }

New-Item -ItemType Directory -Force "$root\dist" | Out-Null
Copy-Item "$root\build\Release\driftline.exe" "$root\dist\" -Force
if (-not $env:VCINSTALLDIR) {   # lets windeployqt include the C++ runtime
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
    if ($vs) { $env:VCINSTALLDIR = "$vs\VC\" }
}
& "$qt\bin\windeployqt.exe" --release --compiler-runtime --no-translations "$root\dist\driftline.exe"
Write-Host "Done: $root\dist\driftline.exe"
if ($Package) { & "$root\packaging\windows\package.ps1" -Qt $qt }
