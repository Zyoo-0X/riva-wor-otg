# Run as Administrator on the phone. Installs rivaotg v13 + rivainput.exe.
$ErrorActionPreference = 'Stop'
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not ([Security.Principal.WindowsPrincipal]$id).IsInRole('Administrators')) { throw 'Run as Administrator' }

$here = $PSScriptRoot
if (Test-Path "$here\out\rivaotg.sys") { $src = "$here\out" } else { $src = $here }
foreach ($f in 'rivaotg.sys', 'rivainput.exe') { if (-not (Test-Path "$src\$f")) { throw "missing $f" } }
$sys = "$env:SystemRoot\System32\drivers\rivaotg.sys"
$app = "$env:ProgramFiles\rivaotg"

# stop the helper (old script or old exe)
Stop-ScheduledTask -TaskName rivainput -ErrorAction SilentlyContinue
Get-Process rivainput -ErrorAction SilentlyContinue | Stop-Process -Force

# the running driver stays in memory until reboot: rename it, then copy the new one
if (Test-Path $sys) {
    if (-not (Test-Path "$sys.bak")) { Copy-Item $sys "$sys.bak" }
    Move-Item $sys "$sys.old-$(Get-Date -Format yyyyMMddHHmmss)" -Force
}
Copy-Item "$src\rivaotg.sys" $sys

if (Get-Service rivaotg -ErrorAction SilentlyContinue) {
    sc.exe config rivaotg binPath= System32\drivers\rivaotg.sys start= auto | Out-Null
} else {
    sc.exe create rivaotg type= kernel start= auto binPath= System32\drivers\rivaotg.sys | Out-Null
}
if ($LASTEXITCODE) { throw "sc.exe failed $LASTEXITCODE" }

New-Item -ItemType Directory $app -Force | Out-Null
Copy-Item "$src\rivainput.exe" $app -Force
$action = New-ScheduledTaskAction -Execute "$app\rivainput.exe"
$trigger = New-ScheduledTaskTrigger -AtLogOn
$who = New-ScheduledTaskPrincipal -GroupId 'S-1-5-32-545' -RunLevel Highest
$set = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero)
Register-ScheduledTask -TaskName rivainput -Action $action -Trigger $trigger -Principal $who -Settings $set -Force | Out-Null

Write-Host 'Done. Restart Windows, log in, wait about 1 minute, then plug in the mouse.'
