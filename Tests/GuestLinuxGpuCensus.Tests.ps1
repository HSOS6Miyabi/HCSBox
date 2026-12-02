[CmdletBinding()]
param([string]$OutputDirectory=(Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-GpuCensus-' + [guid]::NewGuid().ToString('N'))),[string]$WslDistribution='Ubuntu')
$ErrorActionPreference='Stop'
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$repository=Split-Path -Parent $PSScriptRoot
$source=Join-Path $PSScriptRoot 'GuestLinuxGpuCensus.Tests.cpp'
$header=Join-Path $repository 'GuestTool\GuestLinuxGpuMaintenance.h'
foreach($path in @($source,$header)){if(-not(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required production input missing: $path"}}
function ToWslPath([string]$path){$full=[IO.Path]::GetFullPath($path);if($full.Length -lt 3 -or $full[1] -ne ':' -or $full[0] -notmatch '^[A-Za-z]$'){throw "Expected an absolute drive path: $full"};return '/mnt/'+$full.Substring(0,1).ToLowerInvariant()+'/'+$full.Substring(3).Replace([char]92,[char]47)}
$wslSource=ToWslPath $source
$wslInclude=ToWslPath (Join-Path $repository 'GuestTool')
$linuxOutput=ToWslPath $OutputDirectory
$binary=Join-Path $OutputDirectory 'GuestLinuxGpuCensus.Tests'
$wslBinary="$linuxOutput/GuestLinuxGpuCensus.Tests"
& wsl.exe -d $WslDistribution -- g++ -std=c++17 -Wall -Wextra -Werror "-I$wslInclude" $wslSource -lcrypto -pthread -o $wslBinary
if($LASTEXITCODE -ne 0){throw "Production Census fixture compile failed: $LASTEXITCODE"}
& wsl.exe -d $WslDistribution -- $wslBinary
if($LASTEXITCODE -ne 0){throw "Production Census fixture failed: $LASTEXITCODE"}
Write-Output "Production Linux GPU Census tests passed. Output: $OutputDirectory"
