[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$WslDistribution='Ubuntu'
)
$ErrorActionPreference='Stop'
$repository=Split-Path -Parent $PSScriptRoot
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$source=Join-Path $PSScriptRoot 'GuestLinuxGpuProjection.Tests.cpp'
foreach($path in @($source,(Join-Path $repository 'GuestTool\GuestLinuxGpuMaintenance.h'),
        (Join-Path $repository 'GuestTool\GuestLinuxGpuProjection.inl'),
        (Join-Path $repository 'GuestTool\GuestGpuReferenceCensus.h'))){
    if(-not(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required production input missing: $path"}
}
$repoLinux=('/mnt/' + $repository.Substring(0,1).ToLowerInvariant() + $repository.Substring(2).Replace('\','/'))
$sourceLinux=$repoLinux + '/Tests/GuestLinuxGpuProjection.Tests.cpp'
$outputLinux=('/mnt/' + $OutputDirectory.Substring(0,1).ToLowerInvariant() + $OutputDirectory.Substring(2).Replace('\','/'))
$guestToolLinux=$repoLinux + '/GuestTool'
$exeLinux=$outputLinux + '/GuestLinuxGpuProjection.Tests'
$compile=@('g++','-std=c++17','-Wall','-Wextra','-Werror','-I'+$guestToolLinux,$sourceLinux,'-lcrypto','-pthread','-o',$exeLinux)
$wslCompile=@('-d',$WslDistribution,'--')+$compile
& wsl.exe @wslCompile
if($LASTEXITCODE -ne 0){throw "WSL Linux GPU projection compile failed: $LASTEXITCODE"}
& wsl.exe -d $WslDistribution -- $exeLinux
if($LASTEXITCODE -ne 0){throw "WSL Linux GPU projection tests failed: $LASTEXITCODE"}
Write-Output "Production Linux GPU projection tests passed. Output: $OutputDirectory"
