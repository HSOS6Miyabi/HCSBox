#Requires -Version 7.0
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$sourceRoot = Join-Path $repoRoot 'NanaBox'
$servicePath = Join-Path $sourceRoot 'HostDhcpService.cpp'
$lifecyclePath = Join-Path $sourceRoot 'HostDhcpLifecycle.cpp'
$service = [IO.File]::ReadAllText($servicePath)
$lifecycle = [IO.File]::ReadAllText($lifecyclePath)
$hostCompute = [IO.File]::ReadAllText((Join-Path $sourceRoot 'HostCompute.cpp'))
$management = [IO.File]::ReadAllText((Join-Path $sourceRoot 'HostNatManagementScript.h'))
$view = [IO.File]::ReadAllText((Join-Path $sourceRoot 'HostNatDhcpView.h'))

$checks = 0
$failures = [System.Collections.Generic.List[string]]::new()
function Check([bool]$condition, [string]$name) {
    $script:checks++
    if (-not $condition) { $script:failures.Add($name) }
}
function Has([string]$text, [string]$pattern) {
    return [regex]::IsMatch($text, $pattern, [Text.RegularExpressions.RegexOptions]::Singleline)
}

# Compile the production service and supervisor translation units only. The
# objects are never linked or run, so this fixture cannot bind UDP/67 or start a service.
$projectPath = Join-Path $sourceRoot 'NanaBox.vcxproj'
[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$packageVersion = @{}
foreach ($package in @('Mile.Json', 'Mile.Windows.Helpers')) {
    $node = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='$package']/*[local-name()='Version']")
    if (-not $node) { throw "Package version unavailable: $package" }
    $packageVersion[$package] = $node.InnerText
}
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $nugetRoot "mile.json\$($packageVersion['Mile.Json'])\Source\Native"
$helpersInclude = Join-Path $nugetRoot "mile.windows.helpers\$($packageVersion['Mile.Windows.Helpers'])\Source\Native"
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vcvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
if (-not $vcvars -or -not (Test-Path -LiteralPath $vcvars)) { throw 'MSVC x64 toolchain unavailable.' }
$sdkInclude = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Windows Kits\10\Include'
$sdk = Get-ChildItem -LiteralPath $sdkInclude -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $sdk) { throw 'Windows SDK headers unavailable.' }
$cppwinrtInclude = Join-Path $sdk.FullName 'cppwinrt'
foreach ($path in @($jsonInclude, $helpersInclude, (Join-Path $cppwinrtInclude 'winrt\base.h'))) {
    if (-not (Test-Path -LiteralPath $path)) { throw "Compile include unavailable: $path" }
}
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$output = Join-Path $tempRoot ('NanaBox-HostNatDhcpLifecycle-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $output | Out-Null
$batchPath = Join-Path $output 'compile.cmd'
$serviceObject = Join-Path $output 'HostDhcpService.obj'
$lifecycleObject = Join-Path $output 'HostDhcpLifecycle.obj'
@"
@echo off
setlocal DisableDelayedExpansion
call "$vcvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /std:c++20 /EHsc /W4 /WX /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /FIunknwn.h /I"$sourceRoot" /I"$jsonInclude" /I"$helpersInclude" /I"$cppwinrtInclude" "$servicePath" /Fo"$serviceObject"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /c /std:c++20 /EHsc /W4 /WX /utf-8 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /FIunknwn.h /I"$sourceRoot" /I"$jsonInclude" /I"$helpersInclude" /I"$cppwinrtInclude" "$lifecyclePath" /Fo"$lifecycleObject"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batchPath -Encoding utf8NoBOM
$start = [Diagnostics.ProcessStartInfo]::new()
$start.FileName = $env:ComSpec
$start.WorkingDirectory = $output
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.RedirectStandardOutput = $true
$start.RedirectStandardError = $true
$start.Arguments = '/d /s /c ""' + $batchPath + '""'
$process = [Diagnostics.Process]::Start($start)
try {
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) {
        try { $process.Kill($true) } catch { }
        throw "Compile-only timed out; diagnostics are in $output"
    }
    $process.WaitForExit()
    $compileLog = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
    [IO.File]::WriteAllText((Join-Path $output 'compile.log'), $compileLog, [Text.UTF8Encoding]::new($false))
    if ($process.ExitCode -ne 0) { throw "Compile-only failed ($($process.ExitCode)); diagnostics are in $output`n$compileLog" }
} finally { $process.Dispose() }
Check ((Test-Path -LiteralPath $serviceObject -PathType Leaf) -and (Test-Path -LiteralPath $lifecycleObject -PathType Leaf)) 'compile emits service and lifecycle objects only'

# DHCP service source invariants.
$identity = [regex]::Match($service, 'Json Identity\(\) const\s*\{(?<body>.*?)\n\s*\}', 'Singleline').Groups['body'].Value
Check ((Has $service 'IP_PKTINFO') -and (Has $service 'IP_IFLIST') -and (Has $service 'IP_ADD_IFLIST') -and (Has $service 'IP_UNICAST_IF')) 'socket receive and egress filters are configured'
Check ((Has $service 'approvedInterface\s*=\s*info->ipi_ifindex\s*==\s*index') -and (Has $service 'info->ipi_ifindex\s*=\s*index')) 'ingress and egress packet info use the approved interface index'
Check ((Has $service 'MIB_IF_ROW2 row\{\};\s*row\.InterfaceLuid\s*=\s*b\.InterfaceLuid') -and (Has $service 'address\.InterfaceLuid\s*=\s*b\.InterfaceLuid') -and (Has $service 'neighbor\.InterfaceLuid\s*=\s*b\.InterfaceLuid')) 'live interface, gateway, and neighbor checks bind to approved NET_LUID'
Check ((Has $service 'neighbor\.Address\.Ipv4\.sin_addr\.s_addr\s*=\s*htonl\(candidate\)') -and (Has $service 'source\.Ipv4\.sin_addr\.s_addr\s*=\s*htonl\(b\.Configuration\.Gateway\)')) 'ARP probe targets the offered IP using the configured gateway source'
Check ((Has $service 'SO_EXCLUSIVEADDRUSE') -and (Has $service 'local\.sin_port\s*=\s*htons\(67\)') -and -not (Has $service 'SO_REUSEADDR')) 'service configures an exclusive UDP/67 bind'
$save = $service.IndexOf('store.Save(reply.Leases)')
$send = $service.IndexOf('send(socket.Value')
Check (($save -ge 0) -and ($send -gt $save) -and (Has $service 'if \(reply\.Leases != leases\)\s*\{\s*store\.Save\(reply\.Leases\);\s*leases\s*=\s*std::move\(reply\.Leases\);\s*\}')) 'lease publication precedes reply send'
Check ((Has $service 'FlushFileBuffers\(out\.get\(\)\)') -and (Has $service 'MOVEFILE_REPLACE_EXISTING\s*\|\s*MOVEFILE_WRITE_THROUGH')) 'lease file is flushed before atomic write-through replacement'
Check (($identity -match 'NetworkId') -and ($identity -match 'InterfaceGuid') -and ($identity -match 'SettingsFingerprint') -and ($identity -notmatch 'ApprovalRevision|Revision')) 'lease identity uses stable scope fields, not approval revision'
$ready = $service.IndexOf('if (ready) ready();')
Check (($ready -gt $service.IndexOf('bind(socket.Value')) -and ($ready -gt $service.LastIndexOf('WSAIoctl(',$ready))) 'ready callback follows bind and socket extension lookup'
Check ((Has $service 'auto wait = WaitForSingleObject\(stopping, 0\);\s*if \(wait == WAIT_OBJECT_0\) return;\s*if \(wait != WAIT_TIMEOUT\)') -and (Has $service 'auto sendStop = WaitForSingleObject\(stopping, 0\);\s*if \(sendStop == WAIT_OBJECT_0\) return;\s*if \(sendStop != WAIT_TIMEOUT\) winrt::throw_last_error\(\);')) 'worker checks stop in receive loop and immediately before send'
Check ((Has $service 'if \(reply\.Leases != leases\)\s*\{\s*store\.Save\(reply\.Leases\);') -and (Has $service 'sendStop = WaitForSingleObject\(stopping, 0\)')) 'worker saves lease changes before send and checks stop again'

# Lifecycle, revision-envelope, script, and UI contracts.
$statusStart = $lifecycle.IndexOf('bool Status(Json const& expected')
$bindStart = $lifecycle.IndexOf('ServiceBinding Bind(', $statusStart)
$status = $lifecycle.Substring($statusStart, $bindStart - $statusStart)
Check (($status.IndexOf('return false;') -ge 0) -and ($status.IndexOf('return false;') -lt $status.IndexOf('RegSetValueExW')) -and ($status.IndexOf('return true;') -gt $status.IndexOf('RegSetValueExW'))) 'status reports CAS mismatch false and only successful registry writes true'
Check (($lifecycle.IndexOf('faulted.insert(generation)') -lt $lifecycle.IndexOf('Status(record, "DhcpFaulted", error)')) -and ($lifecycle.IndexOf('Status(record, "DhcpFaulted", error)') -lt $lifecycle.IndexOf('diagnosed.insert(generation)'))) 'diagnostics block startup immediately and mark persisted only after successful status write'
Check ((Has $lifecycle 'faulted\.contains\(generationOf\(record\)\)') -and (Has $lifecycle 'diagnose\(pendingDiagnostics,') -and (Has $lifecycle '!faulted\.contains\(generation\)')) 'pending diagnostics retry while the same generation remains blocked from startup'
Check ($lifecycle.Contains('Status(*active, normal ? "DhcpStopped" : "DhcpFaulted", error);')) 'worker failure maps to DhcpFaulted'
$requireRevision = $hostCompute.Contains('bool requireRevision = generation || Action == L"HostNatDhcpDelete";')
$allowRevision = $hostCompute.Contains('bool allowRevision = requireRevision || Action == L"HostNatDhcpInspect";')
$requiredGuard = $hostCompute.Contains('if (requireRevision && !Data.contains("ExpectedRevision")) throw winrt::hresult_invalid_argument();')
$revisionValidation = $hostCompute.Contains('if (revision.size() != 36 || winrt::guid(revision) == winrt::guid{}) throw winrt::hresult_invalid_argument();')
Check ($requireRevision -and $allowRevision -and $requiredGuard -and $revisionValidation) 'Delete requires a valid revision while Inspect accepts it optionally'
$deleteStart = $management.IndexOf("'HostNatDhcpDelete' {")
$deleteEnd = $management.IndexOf("default {throw 'Unknown native NAT management action'}", $deleteStart)
$deleteBlock = $management.Substring($deleteStart, $deleteEnd - $deleteStart)
Check (($deleteBlock.IndexOf('$r.Revision-ne$a.ExpectedRevision') -ge 0) -and ($deleteBlock.IndexOf('$r.Revision-ne$a.ExpectedRevision') -lt $deleteBlock.IndexOf('$r.DhcpApproved-or$r.State-ne')) -and ($deleteBlock.IndexOf('$r.DhcpApproved-or$r.State-ne') -lt $deleteBlock.IndexOf('RemoveOwned $r'))) 'Delete script performs CAS before stop verification and mutation'
$inspectStart = $management.IndexOf("'HostNatDhcpInspect' {")
$inspectEnd = $management.IndexOf("'HostNatDhcpCreate' {", $inspectStart)
$inspectBlock = $management.Substring($inspectStart, $inspectEnd - $inspectStart)
Check (($inspectBlock.Contains('PSObject.Properties')) -and ($inspectBlock.Contains('ExpectedRevision')) -and ($inspectBlock.IndexOf('$r.Revision-ne$a.ExpectedRevision') -lt $inspectBlock.IndexOf('$nic=OwnedSwitch'))) 'Inspect script applies optional CAS before ownership/readback checks'
Check ($view.Contains('arguments["ExpectedRevision"] = record.at("Revision")') -and $view.Contains('else if (action != L"HostNatDhcpList")')) 'UI sends selected revision with Inspect and Delete'

if ($failures.Count) {
    Write-Output ("Host NAT/DHCP targeted fixture: {0} checks, {1} failed" -f $checks, $failures.Count)
    $failures | ForEach-Object { Write-Output ("FAIL: " + $_) }
    Write-Output ("Compile diagnostics: " + $output)
    exit 1
}
Write-Output ("Host NAT/DHCP service + lifecycle: compile-only succeeded; {0} checks passed" -f $checks)
Write-Output ("Compile diagnostics: " + $output)
