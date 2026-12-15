#requires -Version 5.1
#requires -RunAsAdministrator
[CmdletBinding()]
param([Parameter(Mandatory)][string]$PackageDirectory)
$ErrorActionPreference = 'Stop'
$PackageDirectory = (Resolve-Path -LiteralPath $PackageDirectory).Path
$destination = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'HCSBox'
$manifest = Get-Content -LiteralPath (Join-Path $PackageDirectory 'package.json') -Raw | ConvertFrom-Json
if ($manifest.Version -ne 1 -or $manifest.Architecture -ine 'x64' -or -not [Environment]::Is64BitProcess) { throw 'Use an x64 host package and native 64-bit PowerShell.' }
$names = @{}
foreach ($entry in $manifest.Files) {
    $name = [string]$entry.Name
    if (-not $name -or $name -ne [IO.Path]::GetFileName($name) -or $name.Contains(':') -or $names.ContainsKey($name)) { throw 'Invalid package entry.' }
    $file = Get-Item -LiteralPath (Join-Path $PackageDirectory $name)
    if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $file.Length -ne $entry.Size -or (Get-FileHash -LiteralPath $file.FullName).Hash -ine $entry.SHA256) { throw "Package verification failed: $name" }
    $names[$name] = $entry
}
if (-not $names.ContainsKey('NanaBox.exe') -or -not $names.ContainsKey('resources.pri')) { throw 'The host package is incomplete.' }
if (Test-Path -LiteralPath $destination) {
    if ((Get-Item -LiteralPath $destination -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'The application directory cannot be a link.' }
    if (-not (Test-Path -LiteralPath (Join-Path $destination 'package.json'))) { throw 'The existing directory is not an installed HCSBox package.' }
    if (Get-CimInstance Win32_Process | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($destination+'\',[StringComparison]::OrdinalIgnoreCase) }) { throw 'Close the installed HCSBox application before updating.' }
}
[IO.Directory]::CreateDirectory($destination) | Out-Null
$acl = New-Object Security.AccessControl.DirectorySecurity
$acl.SetSecurityDescriptorSddlForm('O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)')
Set-Acl -LiteralPath $destination -AclObject $acl
foreach ($name in $names.Keys) {
    $target = Join-Path $destination $name
    if ((Test-Path -LiteralPath $target) -and ((Get-Item -LiteralPath $target -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw 'An installed component cannot be a link.' }
    Copy-Item -LiteralPath (Join-Path $PackageDirectory $name) -Destination $target -Force
    if ((Get-FileHash -LiteralPath $target).Hash -ine $names[$name].SHA256) { throw "Installed file verification failed: $name" }
}
Copy-Item -LiteralPath (Join-Path $PackageDirectory 'package.json') -Destination (Join-Path $destination 'package.json') -Force
$uninstall = @'
#requires -RunAsAdministrator
$ErrorActionPreference='Stop'
$app=Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'HCSBox'
if ([IO.Path]::GetFullPath($PSScriptRoot) -ine $app -or (Get-Item -LiteralPath $app -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected application location.' }
if (Get-CimInstance Win32_Process | Where-Object {$_.ExecutablePath -and $_.ExecutablePath.StartsWith($app+'\',[StringComparison]::OrdinalIgnoreCase)}) { throw 'Close HCSBox before uninstalling.' }
if (Get-CimInstance Win32_Service | Where-Object {$_.PathName -and $_.PathName.IndexOf($app+'\',[StringComparison]::OrdinalIgnoreCase) -ge 0}) { throw 'A service still references this application. Migrate or remove that registration first.' }
Add-Type -AssemblyName Microsoft.VisualBasic
$shell=New-Object -ComObject WScript.Shell
foreach($folder in @([Environment]::GetFolderPath('Desktop'),[Environment]::GetFolderPath('CommonPrograms'))) {
  foreach($name in @('HCSBox.lnk','DSM - HCSBox.lnk','HCSBox - Authorized Guests.lnk')) {
    $link=Join-Path $folder $name
    if((Test-Path -LiteralPath $link) -and $shell.CreateShortcut($link).TargetPath -ieq (Join-Path $app 'NanaBox.exe')) {[Microsoft.VisualBasic.FileIO.FileSystem]::DeleteFile($link,'OnlyErrorDialogs','SendToRecycleBin')}
  }
}
[Microsoft.VisualBasic.FileIO.FileSystem]::DeleteDirectory($app,'OnlyErrorDialogs','SendToRecycleBin')
Remove-Item -LiteralPath 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\HCSBox' -ErrorAction SilentlyContinue
# VM data, background runtime services and guest registrations are retained.
'@
$uninstallPath=Join-Path $destination 'Uninstall-HCSBox.ps1'
[IO.File]::WriteAllText($uninstallPath,$uninstall,[Text.UTF8Encoding]::new($true))
$shell=New-Object -ComObject WScript.Shell
$exe=Join-Path $destination 'NanaBox.exe'
foreach($folder in @([Environment]::GetFolderPath('Desktop'),[Environment]::GetFolderPath('CommonPrograms'))) {
    $link=$shell.CreateShortcut((Join-Path $folder 'HCSBox.lnk'))
    $link.TargetPath=$exe; $link.Arguments=''; $link.WorkingDirectory=$destination; $link.IconLocation=$exe+',0'; $link.Description='HCSBox virtual machine manager'; $link.Save()
}
$link=$shell.CreateShortcut((Join-Path ([Environment]::GetFolderPath('CommonPrograms')) 'HCSBox - Authorized Guests.lnk'))
$link.TargetPath=$exe; $link.Arguments='--authorized-guests'; $link.WorkingDirectory=$destination
$link.IconLocation=$exe+',0'; $link.Description='View approved running HCSBox guests without elevation'; $link.Save()
$key='HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\HCSBox'
New-Item -Path $key -Force | Out-Null
$powershell=Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
$values=@{DisplayName='HCSBox';DisplayVersion='2.0.1701.0';Publisher='HCSBox contributors';InstallLocation=$destination;DisplayIcon=$exe+',0';UninstallString=('"'+$powershell+'" -NoProfile -ExecutionPolicy Bypass -File "'+$uninstallPath+'"');URLInfoAbout='https://github.com/HSOS6Miyabi/HCSBox';InstallDate=(Get-Date -Format yyyyMMdd)}
foreach($name in $values.Keys) { New-ItemProperty -Path $key -Name $name -Value $values[$name] -PropertyType String -Force | Out-Null }
New-ItemProperty -Path $key -Name NoModify -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path $key -Name NoRepair -Value 1 -PropertyType DWord -Force | Out-Null
Write-Output $destination
