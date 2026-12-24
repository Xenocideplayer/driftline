# Makes the Windows packages from a finished build. Run by: build.ps1 -Package
#   dist\Driftline-<version>-windows-x64.zip         a folder that runs as it is on a PC with nothing installed
#   dist\Driftline-<version>-windows-x64-setup.exe   an installer, made only when Inno Setup is on this PC
param([Parameter(Mandatory)][string]$Qt)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$version = (Select-String -Path "$root\build\CMakeCache.txt" -Pattern '^CMAKE_PROJECT_VERSION:\w+=(.+)$').Matches[0].Groups[1].Value
$name = "Driftline-$version-windows-x64"
$stage = "$root\build\package\$name"

# A fresh folder every time, so nothing left over from an older build is shipped.
if (Test-Path "$root\build\package") { Remove-Item -Recurse -Force "$root\build\package" }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item "$root\build\Release\driftline.exe" $stage
Copy-Item "$PSScriptRoot\README.txt" $stage
& "$Qt\bin\windeployqt.exe" --release --no-compiler-runtime --no-translations "$stage\driftline.exe" | Out-Null
if ($LASTEXITCODE) { throw "windeployqt failed." }

# The C++ runtime goes in as loose DLLs beside the app, so there is nothing to install first.
# Every DLL that anything in the folder asks for must be in the folder, in that runtime, or part of Windows.
if (-not $env:VCINSTALLDIR) { throw "Visual Studio was not found, so the C++ runtime cannot be added." }
$vc = $env:VCINSTALLDIR.TrimEnd('\')
$redist = (Get-Content "$vc\Auxiliary\Build\Microsoft.VCRedistVersion.default.txt").Trim()
$runtime = (Get-Item "$vc\Redist\MSVC\$redist\x64\Microsoft.VC*.CRT").FullName
$dumpbin = (Get-Item "$vc\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe" | Select-Object -Last 1).FullName
$added = @()
$missing = @()
do {
    $grew = $false
    foreach ($file in Get-ChildItem $stage -Recurse -Include *.exe, *.dll) {
        $needs = & $dumpbin /nologo /dependents $file.FullName |
            ForEach-Object { if ($_ -match '^\s+(\S+\.dll)\s*$') { $Matches[1] } }
        foreach ($dll in $needs) {
            if (Test-Path "$stage\$dll") { continue }
            if (Test-Path "$runtime\$dll") {
                Copy-Item "$runtime\$dll" $stage
                $added += $dll.ToLower()
                $grew = $true
            } elseif ($dll -notmatch '^(api|ext)-ms-' -and -not (Test-Path "$env:WINDIR\System32\$dll")) {
                $missing += "$dll (needed by $($file.Name))"
            }
        }
    }
} while ($grew)
if ($missing) { throw "The package is missing: $(($missing | Sort-Object -Unique) -join ', ')" }
Write-Host "C++ runtime $redist added: $(($added | Sort-Object) -join ', ')"

New-Item -ItemType Directory -Force "$root\dist" | Out-Null
$zip = "$root\dist\$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
# Each file is added under a name with "/" in it. Compress-Archive in Windows PowerShell writes "\" instead,
# which the zip format does not allow and which only Windows itself unpacks into folders.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$files = @(Get-ChildItem $stage -Recurse -File)
$archive = [IO.Compression.ZipFile]::Open($zip, 'Create')
foreach ($file in $files) {
    $entry = "$name/" + $file.FullName.Substring($stage.Length + 1).Replace('\', '/')
    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry, 'Optimal')
}
$archive.Dispose()
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
$inZip = @($archive.Entries | ForEach-Object FullName)
$archive.Dispose()
if ($inZip.Count -ne $files.Count -or ($inZip -match '\\') -or ($inZip -notmatch "^$name/")) {
    throw "The zip does not match the folder it was made from: $zip"
}
Write-Host "Done: $zip ($($files.Count) files)"

$iscc = Get-Command ISCC.exe -ErrorAction SilentlyContinue | ForEach-Object Source
if (-not $iscc) {
    $iscc = Get-Item "${env:ProgramFiles(x86)}\Inno Setup *\ISCC.exe", "$env:ProgramFiles\Inno Setup *\ISCC.exe",
        "$env:LOCALAPPDATA\Programs\Inno Setup *\ISCC.exe" -ErrorAction SilentlyContinue |
        Select-Object -Last 1 | ForEach-Object FullName
}
if (-not $iscc) {
    Write-Host "No installer made: Inno Setup is not on this PC. The zip is complete without it."
    exit 0
}
& $iscc /Qp "/DAppVersion=$version" "/DAppFiles=$stage" "/DOutput=$root\dist" "$PSScriptRoot\driftline.iss"
if ($LASTEXITCODE) { throw "Inno Setup could not make the installer." }
Write-Host "Done: $root\dist\$name-setup.exe"
