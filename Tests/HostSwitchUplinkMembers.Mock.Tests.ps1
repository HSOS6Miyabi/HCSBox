$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $repoRoot 'Tests\EmbeddedHostScripts.ps1')
$source = [IO.File]::ReadAllText((Join-Path $repoRoot 'NanaBox\HostCompute.cpp'))
$hostScript = @(Get-EmbeddedHostScripts $source | Where-Object Name -eq 'HostNetworkScript')
if ($hostScript.Count -ne 1) { throw 'Expected one production HostNetworkScript.' }
$tokens = $null; $parseErrors = $null
$ast = [Management.Automation.Language.Parser]::ParseInput($hostScript[0].Source,[ref]$tokens,[ref]$parseErrors)
if ($parseErrors.Count) { throw ('Production script parse failed: ' + $parseErrors[0].Message) }
$definitions = @($ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]},$true))
$memberFunction = @($definitions | Where-Object Name -eq 'HostSwitchUplinkMembers')
if ($memberFunction.Count -ne 1) { throw 'Expected one production HostSwitchUplinkMembers function.' }
. ([scriptblock]::Create($memberFunction[0].Extent.Text))

# This mock shadows the sole Hyper-V query used by the extracted function.
$script:TeamMembers = @()
$script:TeamQueryThrows = $false
function Get-VMSwitchTeam {
    [CmdletBinding()] param($VMSwitch)
    if ($script:TeamQueryThrows) { throw 'Injected team query failure' }
    return @([pscustomobject]@{NetAdapterInterfaceGuid=$script:TeamMembers})
}
function Assert-EqualIds([object[]]$Actual,[string[]]$Expected,[string]$Case) {
    $actualIds = @($Actual | ForEach-Object { ([guid]$_.InterfaceGuid).ToString('D') })
    if (($actualIds -join ',') -cne ($Expected -join ',')) {
        throw "$Case`: expected [$($Expected -join ',')], got [$($actualIds -join ',')]"
    }
}
function Assert-NoMembers([object[]]$Actual,[string]$Case) {
    if (@($Actual).Count -ne 0) { throw "$Case`: expected zero members; got $(@($Actual).Count)" }
}

$idA = [guid]'10000000-0000-0000-0000-000000000001'
$idB = [guid]'10000000-0000-0000-0000-000000000002'
$idMissing = [guid]'10000000-0000-0000-0000-000000000003'
$physical = @(
    [pscustomobject]@{InterfaceGuid=$idA;Name='Ethernet A';InterfaceDescription='Same symmetric adapter'}
    [pscustomobject]@{InterfaceGuid=$idB;Name='Ethernet B';InterfaceDescription='Same symmetric adapter'}
)
$switch = [pscustomobject]@{SwitchType='External';EmbeddedTeamingEnabled=$true}

# Duplicate interface descriptions do not matter: the provider GUID selects the actual member.
$script:TeamMembers = @($idB.ToString('B'))
Assert-EqualIds @(HostSwitchUplinkMembers $switch $physical) @($idB.ToString('D')) 'GUID membership among duplicate descriptions'

# Any unresolvable or duplicated member invalidates the full inventory result.
$script:TeamMembers = @($idA.ToString('B'),$idMissing.ToString('B'))
Assert-NoMembers @(HostSwitchUplinkMembers $switch $physical) 'missing later GUID'
$script:TeamMembers = @($idA.ToString('B'),$idA.ToString('B'))
Assert-NoMembers @(HostSwitchUplinkMembers $switch $physical) 'duplicate GUID'
$script:TeamMembers = @($idA.ToString('B'),'not-a-guid')
Assert-NoMembers @(HostSwitchUplinkMembers $switch $physical) 'malformed later GUID'
$script:TeamQueryThrows = $true
Assert-NoMembers @(HostSwitchUplinkMembers $switch $physical) 'team query failure'
$script:TeamQueryThrows = $false

# Execute the exact production stale-membership guard before the writer boundary.
$guardStart = $hostScript[0].Source.IndexOf('            $expectedIds = @($a.ExpectedUplinkIds | ForEach-Object { [guid]$_ })',[StringComparison]::Ordinal)
$guardEnd = $hostScript[0].Source.IndexOf('            foreach ($adapter in $adapters) {',[StringComparison]::Ordinal)
if ($guardStart -lt 0 -or $guardEnd -le $guardStart) { throw 'Production expected-member guard or writer boundary moved.' }
$guardText = $hostScript[0].Source.Substring($guardStart,$guardEnd-$guardStart)
$script:NativeWriterCalls = 0
function Set-VMSwitchTeam { $script:NativeWriterCalls++ }
$oldIds = @($idA,$idB)
$a = [pscustomobject]@{ExpectedUplinkIds=@($idA.ToString('D'),$idMissing.ToString('D'))}
$staleRejected = $false
try { . ([scriptblock]::Create($guardText)) } catch { $staleRejected = $_.Exception.Message -like '*changed since the switch was loaded*' }
if (-not $staleRejected) { throw 'Stale ExpectedUplinkIds were not rejected by the production guard.' }
if ($script:NativeWriterCalls -ne 0) { throw 'Stale membership reached the mocked Set-VMSwitchTeam writer.' }

Write-Output 'PASS: duplicate descriptions select only the GUID-identified SET member'
Write-Output 'PASS: a missing, duplicate, or malformed later GUID returns zero members'
Write-Output 'PASS: team query failure returns zero members'
Write-Output 'PASS: stale ExpectedUplinkIds reject before Set-VMSwitchTeam'
