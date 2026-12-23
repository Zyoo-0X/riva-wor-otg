$ErrorActionPreference = 'Stop'
nuget install Microsoft.Windows.WDK.ARM64 -Version 10.0.26100.1 -OutputDirectory pk -Source https://api.nuget.org/v3/index.json
if ($LASTEXITCODE) { throw 'nuget failed' }
function Find1($file, $like) {
  $f = Get-ChildItem pk -Recurse -File -Filter $file | Where-Object { $_.FullName -like $like } | Select-Object -First 1
  if (-not $f) { throw "not found: $file ($like)" }
  $f.DirectoryName
}
$km = Find1 ntddk.h '*\km\*'
$shared = Find1 ntdef.h '*\shared\*'
$klib = Find1 ntoskrnl.lib '*\km\arm64\*'
$env:INCLUDE = "$km\crt;$km;$shared;$env:INCLUDE"
New-Item -ItemType Directory out -Force | Out-Null
cl /nologo /c /kernel /W3 /GS- /D_ARM64_ /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000008 driver\otg.c /Footg.obj
if ($LASTEXITCODE) { throw 'compile failed' }
link /nologo /driver /subsystem:native /machine:arm64 /entry:DriverEntry /nodefaultlib /out:out\rivaotg.sys otg.obj "/libpath:$klib" ntoskrnl.lib hal.lib ntstrsafe.lib
if ($LASTEXITCODE) { throw 'link failed' }
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=Riva Test' -NotBefore (Get-Date '2020-01-01') -NotAfter (Get-Date '2035-01-01') -CertStoreLocation Cert:\CurrentUser\My
$sign = (Get-ChildItem pk, "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter signtool.exe | Where-Object FullName -like '*x64*' | Select-Object -First 1).FullName
& $sign sign /fd SHA256 /sha1 $cert.Thumbprint out\rivaotg.sys
if ($LASTEXITCODE) { throw 'sign failed' }
