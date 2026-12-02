[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
$nativeInclude = Join-Path $repository 'NanaBox'
$projectPath = Join-Path $nativeInclude 'NanaBox.vcxproj'
$source = Join-Path $PSScriptRoot 'HcsContainerTypedOptions.Tests.cpp'
foreach ($requiredInput in @($projectPath, (Join-Path $nativeInclude 'HcsContainerTypedOptions.h'),
        (Join-Path $nativeInclude 'HcsContainerEndpointLeases.h'),
        (Join-Path $nativeInclude 'HcnNetworkOwnership.h'), $source)) {
    if (-not (Test-Path -LiteralPath $requiredInput -PathType Leaf)) {
        throw "Required typed-options pure test input was not found: $requiredInput"
    }
}

[xml]$project = Get-Content -LiteralPath $projectPath -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) {
    throw 'Mile.Json package version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
if (-not (Test-Path -LiteralPath (Join-Path $jsonInclude 'Mile.Json.h') -PathType Leaf)) {
    throw 'The project-locked Mile.Json native headers are unavailable.'
}

$compiler = Get-Command g++.exe -ErrorAction SilentlyContinue
if (-not $compiler) { throw 'g++.exe was not found.' }
$executable = Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-HcsContainerTypedOptions-' + [guid]::NewGuid().ToString('N') + '.exe')
try {
    & $compiler.Source '-std=c++20' '-Wall' '-Wextra' '-Werror' `
        "-I$nativeInclude" "-I$jsonInclude" $source '-o' $executable
    if ($LASTEXITCODE -ne 0) { throw "Typed-options pure test compile failed: $LASTEXITCODE" }
    & $executable
    if ($LASTEXITCODE -ne 0) { throw "Typed-options pure test failed: $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $executable -Force -ErrorAction SilentlyContinue
}
