[CmdletBinding()]
param([string]$OutputDirectory=(Join-Path ([IO.Path]::GetTempPath()) ('NanaBox-GpuReferenceCensus-' + [guid]::NewGuid().ToString('N'))))
$ErrorActionPreference='Stop'
$OutputDirectory=[IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$repository=Split-Path -Parent $PSScriptRoot
$source=Join-Path $repository 'Tests\GuestGpuReferenceCensus.Tests.cpp'
$header=Join-Path $repository 'GuestTool\GuestGpuReferenceCensus.h'
foreach($path in @($source,$header)){if(-not(Test-Path -LiteralPath $path -PathType Leaf)){throw "Required production test input missing: $path"}}
function ToWslPath([string]$path){$full=[IO.Path]::GetFullPath($path);if($full.Length -lt 3 -or $full[1] -ne ':' -or $full[0] -notmatch '^[A-Za-z]$'){throw "Expected an absolute drive path: $full"};return '/mnt/'+$full.Substring(0,1).ToLowerInvariant()+'/'+$full.Substring(3).Replace([char]92,[char]47)}
$wslSource=ToWslPath $source
$wslInclude=ToWslPath (Join-Path $repository 'GuestTool')
$linuxOutput=ToWslPath $OutputDirectory
$binary=Join-Path $OutputDirectory 'GuestGpuReferenceCensus.Tests'
$wslBinary="$linuxOutput/GuestGpuReferenceCensus.Tests"
& wsl.exe -d Ubuntu -- g++ -std=c++17 -Wall -Wextra -Werror "-I$wslInclude" $wslSource -o $wslBinary
if($LASTEXITCODE -ne 0){throw "Production census test compile failed: $LASTEXITCODE"}
& wsl.exe -d Ubuntu -- $wslBinary
if($LASTEXITCODE -ne 0){throw "Production census test run failed: $LASTEXITCODE"}
Write-Output "Production GPU reference census fixture tests passed. Output: $OutputDirectory"
