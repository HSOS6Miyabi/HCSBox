#Requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
if (-not $IsWindows) { throw 'The HCN remote endpoint fixture requires Windows and MSVC.' }
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeInclude 'NanaBox.vcxproj'
if (-not (Test-Path -LiteralPath $projectPath -PathType Leaf)) { throw 'NanaBox.vcxproj was not found.' }
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode) { throw 'Mile.Json package version was not found.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$source = Join-Path $PSScriptRoot 'HcnRemoteEndpoints.Tests.cpp'
$header = Join-Path $nativeInclude 'HcnEndpointKinds.h'
$ownershipHeader = Join-Path $nativeInclude 'HcnNetworkOwnership.h'
$modificationHeader = Join-Path $nativeInclude 'HcnResourceModification.h'
foreach ($path in @($source, $header, $ownershipHeader, $modificationHeader, (Join-Path $jsonInclude 'Mile.Json.h'))) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Required endpoint fixture input not found: $path" }
}

$hostSource = [IO.File]::ReadAllText((Join-Path $nativeInclude 'HostCompute.cpp'))
$pageSource = [IO.File]::ReadAllText((Join-Path $nativeInclude 'VirtualMachineSettingsPage.cpp'))
$pageXaml = [IO.File]::ReadAllText((Join-Path $nativeInclude 'VirtualMachineSettingsPage.xaml'))
$english = [IO.File]::ReadAllText((Join-Path $nativeInclude 'Strings\en\VirtualMachineSettingsPage.resw'))
$chinese = [IO.File]::ReadAllText((Join-Path $nativeInclude 'Strings\zh-Hans\VirtualMachineSettingsPage.resw'))
$script:SourceChecks = 0
function Assert-EndpointSource([bool]$condition, [string]$description) {
    $script:SourceChecks++
    if (-not $condition) { throw "Production source check failed: $description" }
}
Assert-EndpointSource ($hostSource.Contains('EndpointApiExportsPresent(HcnResourceApi const& Api)') -and $hostSource.Contains('"HcnDeleteEndpoint"')) 'capability checks actual endpoint API exports'
Assert-EndpointSource ($hostSource.Contains('HcnNetworkOwnership::NormalizeNetworkQuery(')) 'native network queries normalize omitted enum-zero Type'
Assert-EndpointSource ($pageSource.Contains('HcnResourceModification::BuildGuidedNetworkDns(')) 'guided host-network DNS uses the typed DNS helper'
Assert-EndpointSource ($hostSource.Contains('Action == "HcnEndpointCapabilities"') -and $hostSource.Contains('NanaBox::HcnEndpointKinds::Capability(HcnHostBuild(), EndpointApiExportsPresent(Api))')) 'endpoint capability action uses host build and exports'
Assert-EndpointSource ($hostSource.Contains('NanaBox::HcnEndpointKinds::Describe(Properties)')) 'list and inspect classify live endpoint properties'
Assert-EndpointSource ($hostSource.Contains('Arguments.contains("EndpointLocation")') -and $hostSource.Contains('NanaBox::HcnEndpointKinds::BuildCreate(std::move(Data)')) 'create requires an explicit typed location'
Assert-EndpointSource ($hostSource.IndexOf('try { RecordResource(Kind, Id);') -ge 0 -and $hostSource.IndexOf('try { RecordResource(Kind, Id);') -lt $hostSource.IndexOf('{"Applied", true}')) 'create records ownership before returning applied/readback status'
Assert-EndpointSource ($hostSource.Contains('{"Applied", true}') -and $hostSource.Contains('Result["ReadbackSucceeded"] = false;')) 'create remains Applied when post-create readback is pending'
Assert-EndpointSource ($hostSource.Contains('Endpoint created and ownership recorded; inspect before retrying.')) 'readback failure instructs inspection rather than retry'
Assert-EndpointSource ($hostSource.Contains('Classify(Properties) == NanaBox::HcnEndpointKinds::Location::Unknown')) 'malformed endpoint flags reject modification before API apply'
Assert-EndpointSource ($hostSource.Contains('else if (!RegisteredResource(Kind, Id))')) 'existing GUID/Kind ownership gate remains'
Assert-EndpointSource ($hostSource.Contains('Arguments.at("ExpectedProperties")') -and $hostSource.Contains('Api.Apply(Id, Payload)')) 'endpoint Policy changes retain CAS and injected apply path'
Assert-EndpointSource ($pageSource.Contains('Data["EndpointLocation"] = Selected(this->HcnEndpointLocationComboBox())')) 'UI sends explicit location to the shared backend builder'
Assert-EndpointSource ($pageSource.Contains('Result.value("ReadbackSucceeded", false)') -and $pageSource.Contains('HcnEndpointReadbackUnverified')) 'UI handles applied-but-unverified creation without claiming rollback'
Assert-EndpointSource ($pageSource.Contains('HcnEndpointLocationPanel().Visibility(Visible(Kind == L"Endpoint"))')) 'location selector stays available in expert and guided modes'
Assert-EndpointSource ($pageXaml.Contains('x:Name="HcnEndpointLocationComboBox"') -and $pageXaml.Contains('x:Name="HcnRemoteIpv4TextBox"') -and $pageXaml.Contains('x:Name="HcnRemoteMacTextBox"')) 'location and guided remote peer fields are named controls'
Assert-EndpointSource ($english.Contains('Inspect the recorded endpoint before retrying; do not create a duplicate.')) 'localized status warns against duplicate create retry'
Assert-EndpointSource ($chinese.Contains('重试前请检查已登记端点，避免重复创建。')) 'Chinese status also warns against duplicate create retry'
Assert-EndpointSource (-not [IO.File]::ReadAllText($header).Contains('Namespace')) 'typed location helper does not impose a namespace prohibition'

$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found; vswhere.exe is unavailable.' }
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
$outputDirectory = Join-Path ([IO.Path]::GetFullPath([IO.Path]::GetTempPath())) ('NanaBox-HcnRemoteEndpoints-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $outputDirectory | Out-Null
$exe = Join-Path $outputDirectory 'HcnRemoteEndpoints.Tests.exe'
$batch = Join-Path $outputDirectory 'build-and-run.cmd'
@"
@echo off
chcp 65001 >nul
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /I"$repository" /I"$nativeInclude" /I"$jsonInclude" "$source" /Fe"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding utf8NoBOM

$startInfo = [Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.WorkingDirectory = $outputDirectory
$startInfo.UseShellExecute = $false
$startInfo.CreateNoWindow = $true
$startInfo.RedirectStandardOutput = $true
$startInfo.RedirectStandardError = $true
$startInfo.Arguments = '/d /s /c ""' + $batch + '""'
$process = [Diagnostics.Process]::Start($startInfo)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) {
        try { $process.Kill($true) } catch { }
        if (-not $process.WaitForExit(5000)) { throw 'The bounded HCN endpoint fixture did not exit after termination.' }
        $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $log, [Text.UTF8Encoding]::new($false))
        throw "HCN endpoint fixture timed out. Output: $outputDirectory"
    }
    $process.WaitForExit()
    $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    [IO.File]::WriteAllText((Join-Path $outputDirectory 'test.log'), $log, [Text.UTF8Encoding]::new($false))
    if ($process.ExitCode -ne 0) { throw "HCN endpoint fixture failed ($($process.ExitCode)). Output: $outputDirectory`n$log" }
    Write-Output $log.TrimEnd()
    Write-Output "Production source checks: $script:SourceChecks, 0 failures"
    Write-Output "Private compiler output: $outputDirectory"
} finally { $process.Dispose() }
