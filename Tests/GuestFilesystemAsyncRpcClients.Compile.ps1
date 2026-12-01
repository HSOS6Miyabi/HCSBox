[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repository 'NanaBox'
$guestTool = Join-Path $repository 'GuestTool'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') { throw 'OutputDirectory contains characters unsafe for an MSVC batch invocation.' }
$generated = Join-Path $OutputDirectory 'generated-rpc'
New-Item -ItemType Directory -Path $generated -Force | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'Visual Studio vswhere.exe was not found.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$sdkVersion = '10.0.26100.0'
$midl = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\bin\$sdkVersion\x64\midl.exe"
if (-not (Test-Path -LiteralPath $midl -PathType Leaf)) { throw "Windows SDK MIDL was not found: $midl" }

$midlInputs = @(
    @{ Idl = (Join-Path $guestTool 'GuestFilesystemRpc.idl'); Acf = (Join-Path $guestTool 'GuestFilesystemRpc.acf'); Header = 'NanaBox.GuestFilesystemRpc.h'; Client = 'NanaBox.GuestFilesystemRpc_c.c'; Server = 'NanaBox.GuestFilesystemRpc_s.c'; ClientPrefix = 'NbgfsClient_'; ServerPrefix = 'NbgfsServer_' },
    @{ Idl = (Join-Path $native 'GuestFilesystemInventory.idl'); Acf = (Join-Path $native 'GuestFilesystemInventory.acf'); Header = 'NanaBox.GuestFilesystemInventory.h'; Client = 'NanaBox.GuestFilesystemInventory_c.c'; Server = 'NanaBox.GuestFilesystemInventory_s.c'; ClientPrefix = 'NbgfiClient_'; ServerPrefix = 'NbgfiServer_' },
    @{ Idl = (Join-Path $native 'GuestFilesystemMaintenance.idl'); Acf = (Join-Path $native 'GuestFilesystemMaintenance.acf'); Header = 'NanaBox.GuestFilesystemMaintenance.h'; Client = 'NanaBox.GuestFilesystemMaintenance_c.c'; Server = 'NanaBox.GuestFilesystemMaintenance_s.c'; ClientPrefix = 'NbgfmClient_'; ServerPrefix = 'NbgfmServer_' })
$midlBatch = Join-Path $OutputDirectory 'generate-three-async-rpc-headers.cmd'
$midlCommands = [Collections.Generic.List[string]]::new()
foreach ($item in $midlInputs) {
    $midlCommands.Add("`"$midl`" /nologo /env x64 /robust /Oicf /acf `"$($item.Acf)`" /client stub /server stub /prefix client $($item.ClientPrefix) /prefix server $($item.ServerPrefix) /h $($item.Header) /cstub $($item.Client) /sstub $($item.Server) /out `"$generated\.`" `"$($item.Idl)`"")
    $midlCommands.Add('if errorlevel 1 exit /b %errorlevel%')
}
$midlBody = "@echo off`r`ncall `"$vcvars`" >nul`r`nif errorlevel 1 exit /b %errorlevel%`r`n" + ($midlCommands -join "`r`n") + "`r`nexit /b 0`r`n"
[IO.File]::WriteAllText($midlBatch, $midlBody, [Text.Encoding]::ASCII)
& $env:ComSpec /d /c $midlBatch
if ($LASTEXITCODE -ne 0) { throw "Async RPC MIDL generation failed: $LASTEXITCODE" }

$project = [xml](Get-Content -LiteralPath (Join-Path $native 'NanaBox.vcxproj') -Raw)
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) { throw 'Mile.Json package version was not found.' }
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$helpersInclude = Join-Path $packageRoot 'mile.windows.helpers\1.0.1427\Source\Native'
$includes = @("/I$native", "/I$guestTool", "/I$generated", "/I$jsonInclude", "/I$helpersInclude") -join ' '
$units = @(
    @{ Source = (Join-Path $guestTool 'GuestFilesystemRpcClient.cpp'); Object = 'GuestFilesystemRpcClient.obj'; Standard = 'c++17' },
    @{ Source = (Join-Path $native 'GuestFilesystemInventoryRpcClient.cpp'); Object = 'GuestFilesystemInventoryRpcClient.obj'; Standard = 'c++20' },
    @{ Source = (Join-Path $native 'GuestFilesystemMaintenanceRpcClient.cpp'); Object = 'GuestFilesystemMaintenanceRpcClient.obj'; Standard = 'c++20' })
$batch = Join-Path $OutputDirectory 'compile-three-async-rpc-clients.cmd'
$commands = [Collections.Generic.List[string]]::new()
foreach ($unit in $units) {
    $obj = Join-Path $OutputDirectory $unit.Object
    $commands.Add("cl /nologo /std:$($unit.Standard) /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE /Y- $includes /c `"$($unit.Source)`" /Fo`"$obj`"")
    $commands.Add('if errorlevel 1 exit /b %errorlevel%')
}
$body = "@echo off`r`ncall `"$vcvars`" >nul`r`nif errorlevel 1 exit /b %errorlevel%`r`n" + ($commands -join "`r`n") + "`r`nexit /b 0`r`n"
[IO.File]::WriteAllText($batch, $body, [Text.Encoding]::ASCII)
& $env:ComSpec /d /c $batch
if ($LASTEXITCODE -ne 0) { throw "One or more async RPC client compile-only checks failed: $LASTEXITCODE" }
foreach ($unit in $units) {
    if (-not (Test-Path -LiteralPath (Join-Path $OutputDirectory $unit.Object) -PathType Leaf)) { throw "Object was not produced: $($unit.Object)" }
}
Write-Output "All three async RPC client translation units compiled. No client executable was linked or run. Output: $OutputDirectory"
