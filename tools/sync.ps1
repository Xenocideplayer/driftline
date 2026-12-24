# Run from a private work copy: brings it up to date with the main folder, leaving the files you own alone.
#   tools\sync.ps1 -Keep src\mything.cpp,src\mything.h,tests\test_mything.cpp
#   tools\sync.ps1 -Keep ... -WaitFor TOOLS_READY.txt      waits (up to -TimeoutMin, default 9) for that file to
#                                                          appear in the main folder first; exit code 2 = not yet
param([string[]]$Keep = @(), [string]$WaitFor, [int]$TimeoutMin = 9,
      [string]$Main = 'C:\Users\Gener\ClaudeProjects\driftline')
$root = Split-Path -Parent $PSScriptRoot
if ((Resolve-Path $root).Path -eq (Resolve-Path $Main).Path) { Write-Host 'This is the main folder; nothing to sync.'; exit 1 }
if ($WaitFor) {
    $deadline = (Get-Date).AddMinutes($TimeoutMin)
    while (-not (Test-Path (Join-Path $Main $WaitFor))) {
        if ((Get-Date) -gt $deadline) { Write-Host "NOT READY: $WaitFor is not in the main folder yet ($(Get-Date -Format HH:mm)). Call again to keep waiting."; exit 2 }
        Start-Sleep -Seconds 10
    }
    Write-Host "READY: $WaitFor is there."
}
$skip = @()
foreach ($k in $Keep) { foreach ($one in ($k -split ',')) {
    $one = $one.Trim().Replace('/', '\')
    if ($one -and (Test-Path (Join-Path $root $one))) { $skip += (Join-Path $Main $one) }
} }
$skip += (Join-Path $Main 'HANDOFF.md')
$log = robocopy $Main $root /E /XD build build-linux dist scratch .git /XF $skip /NJH /NJS /NDL /NP /NC /NS
if ($LASTEXITCODE -ge 8) { Write-Host 'sync failed'; exit 1 }
$changed = @($log | Where-Object { $_.Trim() } | ForEach-Object { $_.Trim() })
Write-Host "Synced from main: $($changed.Count) file(s) updated."
$changed | Select-Object -First 60 | ForEach-Object { Write-Host "  $_" }
exit 0
