[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-HcsContainerCatalog-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($OutputDirectory -match '[%!' + '"' + "`r`n" + ']') {
    throw 'OutputDirectory contains characters unsafe for a temporary MSVC batch invocation.'
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

[xml]$project = Get-Content -LiteralPath (Join-Path $repository 'NanaBox\NanaBox.vcxproj') -Raw
$versionNode = $project.SelectSingleNode("//*[local-name()='PackageReference' and @Include='Mile.Json']/*[local-name()='Version']")
if (-not $versionNode -or [string]::IsNullOrWhiteSpace($versionNode.InnerText)) {
    throw 'Mile.Json PackageReference version was not found in NanaBox.vcxproj.'
}
$packageRoot = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { Join-Path $env:USERPROFILE '.nuget\packages' }
$jsonInclude = Join-Path $packageRoot (Join-Path 'mile.json' (Join-Path $versionNode.InnerText 'Source\Native'))
$nativeInclude = Join-Path $repository 'NanaBox'
$helpersInclude = Join-Path $packageRoot 'mile.windows.helpers\1.0.1427\Source\Native'
$source = Join-Path $PSScriptRoot 'HcsContainerCatalog.Tests.cpp'
foreach ($input in @((Join-Path $jsonInclude 'Mile.Json.h'),
        (Join-Path $jsonInclude 'Mile.Json.Implementation\json.hpp'),
        (Join-Path $helpersInclude 'Mile.Helpers.CppBase.h'),
        (Join-Path $nativeInclude 'HcsContainerManagement.h'), $source)) {
    if (-not (Test-Path -LiteralPath $input -PathType Leaf)) { throw "Required HCS container test input not found: $input" }
}

$clCommand = Get-Command cl.exe -ErrorAction SilentlyContinue
$vsvars = $null
if (-not $clCommand) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) { throw 'MSVC was not found on PATH and vswhere.exe is unavailable.' }
    $vsvars = & $vswhere -latest -products '*' -find 'VC\Auxiliary\Build\vcvars64.bat' | Select-Object -First 1
    if (-not $vsvars -or -not (Test-Path -LiteralPath $vsvars -PathType Leaf)) { throw 'No Visual Studio x64 C++ toolchain was found.' }
}

$exe = Join-Path $OutputDirectory 'HcsContainerCatalog.Tests.exe'
$obj = Join-Path $OutputDirectory 'HcsContainerCatalog.Tests.obj'
$pdb = Join-Path $OutputDirectory 'HcsContainerCatalog.Tests.pdb'
$includes = @("/I$nativeInclude", "/I$jsonInclude", "/I$helpersInclude")
if ($clCommand) {
    & $clCommand.Source /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE @includes `
        /c $source "/Fo$obj" "/Fd$pdb"
    if ($LASTEXITCODE -ne 0) { throw "HCS container catalog test compile failed: $LASTEXITCODE" }
    & link.exe /nologo $obj ole32.lib runtimeobject.lib oleaut32.lib advapi32.lib "/OUT:$exe"
    if ($LASTEXITCODE -ne 0) { throw "HCS container catalog test link failed: $LASTEXITCODE" }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "HCS container catalog tests failed: $LASTEXITCODE" }
} else {
    $batch = Join-Path $OutputDirectory 'build-hcs-container-catalog-tests.cmd'
    $quotedIncludes = $includes -join ' '
    @"
@echo off
call "$vsvars" >nul
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++20 /EHsc /W4 /WX /utf-8 /DUNICODE /D_UNICODE $quotedIncludes /c "$source" /Fo"$obj" /Fd"$pdb"
if errorlevel 1 exit /b %errorlevel%
link /nologo "$obj" ole32.lib runtimeobject.lib oleaut32.lib advapi32.lib /OUT:"$exe"
if errorlevel 1 exit /b %errorlevel%
"$exe"
exit /b %errorlevel%
"@ | Set-Content -LiteralPath $batch -Encoding ascii
    & $env:ComSpec /d /c $batch
    if ($LASTEXITCODE -ne 0) { throw "HCS container catalog build or tests failed: $LASTEXITCODE" }
}
$managementSource = Get-Content -LiteralPath (Join-Path $nativeInclude 'HcsContainerManagement.h') -Raw
$resourceAdmission = $managementSource.Substring($managementSource.IndexOf('struct Resources'))
foreach ($contract in @(
        @{ Pattern = 'selected\.at\("Phase"\)!="Ready"'; Name = 'writable layer must remain Ready' },
        @{ Pattern = 'selected\.at\("Kind"\)!=\(writable\?"Writable":"ReadOnly"\)'; Name = 'managed layer kind must match' },
        @{ Pattern = 'selected\.at\("Parents"\)!=Json\(configuration\.LayerIds\)'; Name = 'writable layer parent chain must be identical' },
        @{ Pattern = 'selected\.at\("Operation"\)!="DetachStorageFilter"'; Name = 'only detach operation may follow initialization' },
        @{ Pattern = 'FAILED\(static_cast<HRESULT>\(HcsLayers::Unsigned\(selected\.at\("LastHResult"\)\)\)\)'; Name = 'detached filter must have successful HRESULT' },
        @{ Pattern = 'if\(writable&&reference!=item\.at\("Id"\)\)'; Name = 'writable layer references remain exclusive' },
        @{ Pattern = 'PinOwnedDirectory\(store\.ReadWitness\(id\)\)'; Name = 'directory witness remains pinned' }
    )) {
    if ($resourceAdmission -notmatch $contract.Pattern) {
        throw "Container resource admission contract missing: $($contract.Name)"
    }
    Write-Output "Verified source contract: $($contract.Name)"
}
Write-Output "HCS container catalog tests passed. Output: $OutputDirectory"
