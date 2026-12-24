# Run as Administrator. Removes the helper and the driver service. usbehci is not touched.
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
if (-not ([Security.Principal.WindowsPrincipal]$id).IsInRole('Administrators')) { throw 'Run as Administrator' }
Stop-ScheduledTask -TaskName rivainput -ErrorAction SilentlyContinue
Unregister-ScheduledTask -TaskName rivainput -Confirm:$false -ErrorAction SilentlyContinue
Get-Process rivainput -ErrorAction SilentlyContinue | Stop-Process -Force
Remove-Item "$env:ProgramFiles\rivaotg" -Recurse -Force -ErrorAction SilentlyContinue
sc.exe config rivaotg start= disabled
sc.exe delete rivaotg
Write-Host 'Removed. Restart Windows. (C:\Windows\System32\drivers\rivaotg.sys* can be deleted after that.)'
