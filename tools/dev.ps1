# Builds this copy of Driftline and runs its tests, printing a short summary.
#   tools\dev.ps1                         build, then every test suite
#   tools\dev.ps1 -Suite Core             one suite
#   tools\dev.ps1 -Suite Core -Function zoomStaysSharp     one test function
#   tools\dev.ps1 -NoTest                 build only
#   tools\dev.ps1 -Visible                show real windows (default: an invisible "offscreen" display)
#   tools\dev.ps1 -Shots C:\some\folder   save the screenshots tests take with shot()
# Logs land in build\dev-out\ (build.log and one <Suite>.txt per suite).
param(
    [string]$Suite,
    [string]$Function,
    [switch]$NoTest,
    [switch]$Visible,
    [string]$Shots,
    [int]$TimeoutSec = 300,
    [switch]$Fast
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$qt = if ($env:QTDIR) { $env:QTDIR } else { "$env:USERPROFILE\Tools\Qt\6.8.3\msvc2022_64" }
if (-not (Test-Path "$qt\bin\Qt6Core.dll")) { Write-Host "Qt not found at $qt. Set QTDIR."; exit 1 }
$build = "$root\build"
$out = "$build\dev-out"
New-Item -ItemType Directory -Force $out | Out-Null

$extra = ''
if ($Fast) { $env:CL = '/MP'; $extra = '/m' }
cmd /c "cmake -S `"$root`" -B `"$build`" -DCMAKE_PREFIX_PATH=`"$qt`" > `"$out\configure.log`" 2>&1"
if ($LASTEXITCODE) { Get-Content "$out\configure.log" -Tail 30; Write-Host "CONFIGURE FAILED"; exit 1 }
# A new file with Q_OBJECT in it is not always noticed by the build: make the moc step run again whenever
# the list of files changed.
Get-ChildItem "$build\CMakeFiles" -Directory -Filter '*_autogen.dir' -ErrorAction SilentlyContinue | ForEach-Object {
    $info = Join-Path $_.FullName 'AutogenInfo.json'
    $stamp = Join-Path $build (($_.Name -replace '\.dir$', '') + '\timestamp_Release')
    if ((Test-Path $info) -and (Test-Path $stamp) -and ((Get-Item $info).LastWriteTime -gt (Get-Item $stamp).LastWriteTime)) {
        Remove-Item $stamp
    }
}
cmd /c "cmake --build `"$build`" --config Release -- /nologo /v:m /clp:NoSummary $extra > `"$out\build.log`" 2>&1"
if ($LASTEXITCODE) {
    Select-String -Path "$out\build.log" -Pattern '(: error |: fatal error |LINK : )' |
        Select-Object -First 40 | ForEach-Object { $_.Line.Trim() }
    Write-Host "BUILD FAILED (full log: $out\build.log)"
    exit 1
}
$warnings = (Select-String -Path "$out\build.log" -Pattern ': warning ' | Measure-Object).Count
Write-Host "BUILD OK ($warnings warnings; log: $out\build.log)"
if ($NoTest) { exit 0 }

$env:PATH = "$qt\bin;$env:PATH"
if (-not $Visible) {
    $env:QT_QPA_PLATFORM = 'offscreen'
    if (-not $env:QT_QPA_FONTDIR) { $env:QT_QPA_FONTDIR = "$env:WINDIR\Fonts" }
}
if ($Shots) {
    New-Item -ItemType Directory -Force $Shots | Out-Null
    $env:DRIFTLINE_SHOTS = (Resolve-Path $Shots).Path
}
$exe = "$build\Release\driftline_tests.exe"
$names = if ($Suite) { @($Suite) } else { @(& $exe --list) }
$bad = 0
foreach ($n in $names) {
    $log = "$out\$n.txt"
    $argList = @($n)
    if ($Function) { $argList += $Function }
    $argList += @('-o', "`"$log,txt`"")
    if (Test-Path $log) { Remove-Item $log }
    $p = Start-Process -FilePath $exe -ArgumentList $argList -RedirectStandardError "$out\$n.err.txt" -PassThru -NoNewWindow
    $null = $p.Handle
    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        Stop-Process -Id $p.Id -Force
        Write-Host "${n}: HUNG, stopped after $TimeoutSec s (log: $log)"
        $bad++
        continue
    }
    $lines = @(Get-Content $log -ErrorAction SilentlyContinue)
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^(FAIL!|XPASS|QFATAL)') {
            Write-Host "  $($lines[$i])"
            if ($i + 1 -lt $lines.Count -and $lines[$i + 1] -match 'location|Loc:') { Write-Host "  $($lines[$i + 1].Trim())" }
        }
    }
    $totals = $lines | Where-Object { $_ -match '^Totals' } | Select-Object -Last 1
    if ($p.ExitCode -ne 0 -or -not $totals) {
        $bad++
        if (-not $totals) { Write-Host "  (no totals: the suite crashed or printed nothing; see $log and $out\$n.err.txt)" }
    }
    Write-Host "${n}: $totals"
}
if ($bad) { Write-Host "TESTS FAILED in $bad suite(s)"; exit 1 }
Write-Host "ALL TESTS PASSED"
