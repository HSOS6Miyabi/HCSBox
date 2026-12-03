[CmdletBinding()]
param([string]$OutputDirectory = (Join-Path $env:TEMP 'NanaBox-ContainerCredentialGuardPrivateJson'))
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$servicePath = Join-Path $repo 'NanaBox\HcsContainerCredentialGuardService.h'
$corePath = Join-Path $repo 'NanaBox\HcsContainerCredentialGuard.h'
$nativePath = Join-Path $repo 'NanaBox\HcsContainerCredentialGuardNative.h'
$managementPath = Join-Path $repo 'NanaBox\HcsContainerManagement.h'
$serviceText = Get-Content -LiteralPath $servicePath -Raw
$coreText = Get-Content -LiteralPath $corePath -Raw
$nativeText = Get-Content -LiteralPath $nativePath -Raw
$managementText = Get-Content -LiteralPath $managementPath -Raw

$start = $serviceText.IndexOf('inline Inventory ExecuteOwned(')
$end = if ($start -ge 0) { $serviceText.IndexOf('inline Json CreateOwnedContainerLocked(', $start) } else { -1 }
if ($start -lt 0 -or $end -lt 0) { throw 'ExecuteOwned wrapper source was not found.' }
$wrapperBody = $serviceText.Substring($start, $end - $start)
$delegate = $wrapperBody.IndexOf('auto result=ExecuteWithEffects(effects,request,input);')
$diagnostics = $wrapperBody.IndexOf('HostedCcg::SocketStore(store).Diagnostic(')
if ($delegate -lt 0 -or $wrapperBody.Contains('QueryPrivate') -or ($diagnostics -ge 0 -and $diagnostics -lt $delegate)) {
    throw 'ExecuteOwned must delegate to the shared preflight before any wrapper diagnostics and must not query native state itself.'
}
$managerStart = $coreText.IndexOf('Inventory Execute(Request const& request')
$managerEnd = if ($managerStart -ge 0) { $coreText.IndexOf('// Typed UI selection', $managerStart) } else { -1 }
if ($managerStart -lt 0 -or $managerEnd -lt 0) { throw 'Shared CCG manager source was not found.' }
$managerBody = $coreText.Substring($managerStart, $managerEnd - $managerStart)
$inspectStart = $managerBody.IndexOf('if(request.Operation==Action::Inspect||request.Operation==Action::Reconcile)')
$inspectEnd = if ($inspectStart -ge 0) { $managerBody.IndexOf('if(catalog.Revision>', $inspectStart) } else { -1 }
if ($inspectStart -lt 0 -or $inspectEnd -lt 0) { throw 'CCG inspect/reconcile preflight source was not found.' }
$inspectBody = $managerBody.Substring($inspectStart, $inspectEnd - $inspectStart)
$preflightMarkers = @(
    'Expected(catalog,request);',
    'found->OwnerSid!=owner||found->Epoch!=request.ExpectedEpoch',
    'try{native=E.QueryPrivate();verified=true;}catch(...){}'
)
$position = -1
foreach ($marker in $preflightMarkers) {
    $next = $managerBody.IndexOf($marker, $position + 1, [StringComparison]::Ordinal)
    if ($next -lt 0) { throw "CCG preflight source order missing: $marker" }
    $position = $next
}
$fixtureText = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'ContainerCredentialGuardPrivateJson.Tests.cpp') -Raw
if (-not $fixtureText.Contains('staleRejected && staleEffects.queries == 0') -or
    -not $fixtureText.Contains('foreignRejected && foreignEffects.queries == 0') -or
    -not $fixtureText.Contains('epochRejected && epochEffects.queries == 0')) {
    throw 'Shared Effects fixture must prove stale revision, foreign owner and stale epoch reject before native query.'
}
if (-not $serviceText.Contains('PrivateJson nativeDocument(std::move(pins.NativeDocument))') -or
    -not $serviceText.Contains('PrivateJson Unseal(') -or
    -not $serviceText.Contains('bool RetireProtectedSecretLocked(Record const& record)override')) {
    throw 'Private JSON ownership or durable secret-retirement source seam is missing.'
}
if (-not $coreText.Contains('auto node=object.extract(object.begin())') -or
    -not $coreText.Contains('WipePrivateJson(node.mapped());WipeString(node.key())') -or
    -not $coreText.Contains('else if(value.is_array())for(auto& item:value)WipePrivateJson(item)') -or
    -not $coreText.Contains('else if(value.is_binary())')) {
    throw 'Recursive byte-wipe source does not cover nested JSON keys, values and binary data.'
}
if (-not $nativeText.Contains('PrivateJson document(Json::parse(utf8.PrivateValue(),nullptr,false))') -or
    -not $managementText.Contains('ContainerCCG::PrivateJson properties(Query(system.Handle))') -or
    -not $managementText.Contains('return PublicIdentity(properties.Value);') -or
    -not $managementText.Contains('static Json PublicIdentity(Json const& value)')) {
    throw 'Native response trees or credentialed create identity whitelist are not guarded.'
}
$identityStart = $managementText.IndexOf('static Json PublicIdentity(Json const& value)')
$identityEnd = if ($identityStart -ge 0) { $managementText.IndexOf('    Json Query(HCS_SYSTEM handle)', $identityStart) } else { -1 }
if ($identityStart -lt 0 -or $identityEnd -lt 0) { throw 'PublicIdentity whitelist was not found.' }
$identityBody = $managementText.Substring($identityStart, $identityEnd - $identityStart)
if (-not $identityBody.Contains('Json result{{"SystemType","Container"},{"Owner",owner},{"RuntimeId",runtime},{"State",state}};') -or
    $identityBody.Contains('CredentialSpec') -or $identityBody.Contains('Cookie') -or $identityBody.Contains('CredentialGuard')) {
    throw 'PublicIdentity must not copy credential or cookie fields.'
}

$projectPath = Join-Path $repo 'NanaBox\NanaBox.vcxproj'
$project = [xml](Get-Content -LiteralPath $projectPath -Raw)
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode) { throw 'Mile.Json version is missing from NanaBox.vcxproj.' }
$nugetRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$include = Join-Path $nugetRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $include 'Mile.Json.h'))) { throw 'The locked Mile.Json native header is unavailable.' }
$compiler = Get-Command g++.exe -ErrorAction SilentlyContinue
if (-not $compiler) { throw 'g++.exe was not found.' }
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source = Join-Path $PSScriptRoot 'ContainerCredentialGuardPrivateJson.Tests.cpp'
$exe = Join-Path $OutputDirectory 'ContainerCredentialGuardPrivateJson.Tests.exe'
& $compiler.Source '-std=c++20' '-Wall' '-Wextra' '-Werror' '-I' $include $source '-o' $exe
if ($LASTEXITCODE -ne 0) { throw "CCG PrivateJson fixture compile failed: $LASTEXITCODE" }
& $exe
if ($LASTEXITCODE -ne 0) { throw "CCG PrivateJson fixture failed: $LASTEXITCODE" }
Write-Output "CCG PrivateJson fixture passed. Output: $OutputDirectory"
