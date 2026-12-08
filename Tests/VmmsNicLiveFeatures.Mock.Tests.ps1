$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$source = Get-Content (Join-Path $repo 'NanaBox\HostCompute.cpp') -Raw
$match = [regex]::Match($source, 'LR"NBVMNIC\((.*?)\)NBVMNIC"', 'Singleline')
if (-not $match.Success) { throw 'Could not extract the production NBVMNIC function block.' }
Invoke-Expression $match.Groups[1].Value

$global:nic = $null
$global:available = @('VMNetworkAdapter','MinimumBandwidthAbsolute','MaximumBandwidth','PortMirroring','AllowTeaming','VmqWeight','IPsecOffloadMaximumSecurityAssociation')
$global:mismatch = $false
$realGetCommand = Microsoft.PowerShell.Core\Get-Command -Name Get-Command -CommandType Cmdlet
function Get-Command {
    param([string]$Name,[string]$CommandType,[string]$ErrorAction)
    if ($Name -eq 'Set-VMNetworkAdapter' -or $Name -eq 'Hyper-V\Set-VMNetworkAdapter') {
        $parameters = @{}; foreach ($item in $global:available) { $parameters[$item] = $true }
        $nativeParams = @($global:available | ForEach-Object { [pscustomobject]@{Name=$_} })
        return [pscustomobject]@{Parameters=$parameters;ParameterSets=@([pscustomobject]@{Name='ResourceObject';Parameters=$nativeParams})}
    }
    if ($Name -eq 'Set-VMNetworkAdapterVlan') { return [pscustomobject]@{Name=$Name} }
    & $realGetCommand @PSBoundParameters
}
function Get-VMNetworkAdapterVlan { param($VMNetworkAdapter,$ErrorAction) @([pscustomobject]@{OperationMode='Untagged';AccessVlanId=$null}) }
function Get-VMNetworkAdapter { param($VM,$ErrorAction) @($global:nic) }
function Select-Device { param($Items,$Id,$Kind) $Items[0] }
function global:Set-VMNetworkAdapter {
    param($VMNetworkAdapter,[long]$MinimumBandwidthAbsolute,[long]$MaximumBandwidth,$PortMirroring,$AllowTeaming,$VmqWeight,$IPsecOffloadMaximumSecurityAssociation,$Confirm)
    if ($PSBoundParameters.ContainsKey('MinimumBandwidthAbsolute')) { $global:nic.BandwidthSetting.MinimumBandwidthAbsolute=$MinimumBandwidthAbsolute }
    if ($PSBoundParameters.ContainsKey('MaximumBandwidth')) { $global:nic.BandwidthSetting.MaximumBandwidth=$MaximumBandwidth }
    foreach ($key in @('PortMirroring','AllowTeaming','VmqWeight','IPsecOffloadMaximumSecurityAssociation')) {
        if ($PSBoundParameters.ContainsKey($key) -and -not ($global:mismatch -and $key -eq 'PortMirroring')) {
            $target = if ($key -eq 'IPsecOffloadMaximumSecurityAssociation') {'IPsecOffloadMaxSA'} else {$key}
            $global:nic.$target=$PSBoundParameters[$key]
        }
    }
}
$module = New-Module -Name 'Hyper-V' -ScriptBlock {
    function Set-VMNetworkAdapter {
        param([Parameter(Mandatory)]$VMNetworkAdapter,[long]$MinimumBandwidthAbsolute,[long]$MaximumBandwidth,$PortMirroring,$AllowTeaming,$VmqWeight,$IPsecOffloadMaximumSecurityAssociation,$Confirm)
        if ($PSBoundParameters.ContainsKey('MinimumBandwidthAbsolute')) { $global:nic.BandwidthSetting.MinimumBandwidthAbsolute=$MinimumBandwidthAbsolute }
        if ($PSBoundParameters.ContainsKey('MaximumBandwidth')) { $global:nic.BandwidthSetting.MaximumBandwidth=$MaximumBandwidth }
        foreach ($key in @('PortMirroring','AllowTeaming','VmqWeight','IPsecOffloadMaximumSecurityAssociation')) {
            if ($PSBoundParameters.ContainsKey($key) -and -not ($global:mismatch -and $key -eq 'PortMirroring')) {
                $target = if ($key -eq 'IPsecOffloadMaximumSecurityAssociation') {'IPsecOffloadMaxSA'} else {$key}
                $global:nic.$target=$PSBoundParameters[$key]
            }
        }
    }
    Export-ModuleMember -Function Set-VMNetworkAdapter
}
Import-Module $module -Force
function Assert($condition,$message) { if (-not $condition) { throw "FAIL: $message" }; $script:passed++ }
$script:passed=0
Assert ((Read-NicBandwidth '8000000') -ceq '8000000') 'exact bit rate string retained'
Assert ($null -eq (Read-NicBandwidth '-8')) 'negative rate rejected'
Assert ($null -eq (Read-NicBandwidth '7')) 'non-multiple-of-eight rate rejected'
Assert ($null -eq (Read-NicBandwidth '9223372036854775808')) 'signed 64-bit overflow rejected'

$vm=[pscustomobject]@{Id='vm'}
$global:nic=[pscustomobject]@{Id='nic';Name='test';SwitchId='switch';ClusterMonitored=$false;DeviceNaming='Off';DhcpGuard='Off';RouterGuard='Off';MacAddressSpoofing='Off';DynamicMacAddressEnabled=$true;MacAddress='001122334455';PortMirroring='None';AllowTeaming=$false;VmqWeight=[uint32]100;IPsecOffloadMaxSA=[uint32]512;BandwidthSetting=[pscustomobject]@{MinimumBandwidthAbsolute=[long]8000000;MaximumBandwidth=[long]16000000;MinimumBandwidthWeight=[uint32]20}}
$state=Describe-NicState $vm $global:nic
Assert ($state.Supports.Bandwidth) 'native ResourceObject bandwidth parameters available'
$stale=$false; try { $script:a=[pscustomobject]@{ExpectedNicRevision=('0'*64)}; Require-NicState $vm $global:nic Bandwidth } catch { $stale=$_.Exception.Message -match 'changed after inspection' }
Assert $stale 'revision mismatch rejects before write'

$global:available=@('MinimumBandwidthAbsolute','MaximumBandwidth','PortMirroring','AllowTeaming','VmqWeight','IPsecOffloadMaximumSecurityAssociation')
$unavailable=Describe-NicState $vm $global:nic
$script:a=[pscustomobject]@{ExpectedNicRevision=$unavailable.Revision}
$unsupported=$false; try { Require-NicState $vm $global:nic Bandwidth } catch { $unsupported=$_.Exception.Message -match 'cannot expose or change' }
Assert (-not $unavailable.Supports.Bandwidth -and $unsupported) 'missing native VMNetworkAdapter parameter reports unsupported'

$global:available=@('VMNetworkAdapter','MinimumBandwidthAbsolute','MaximumBandwidth','PortMirroring','AllowTeaming','VmqWeight','IPsecOffloadMaximumSecurityAssociation')
$before=Describe-NicState $vm $global:nic
$script:a=[pscustomobject]@{ExpectedNicRevision=$before.Revision;DeviceId='Nic:nic'}
$result=Set-VerifiedNicState $vm Bandwidth @{MinimumBandwidth='8000000';MaximumBandwidth='24000000'} @{MinimumBandwidthAbsolute=[long]8000000;MaximumBandwidth=[long]24000000}
Assert ($global:nic.BandwidthSetting.MinimumBandwidthWeight -eq 20 -and $result.MaximumBandwidth -ceq '24000000') 'unchanged minimum preserves weight while maximum updates'
$global:mismatch=$true
$before=Describe-NicState $vm $global:nic; $script:a.ExpectedNicRevision=$before.Revision
$mismatchCaught=$false; try { Set-VerifiedNicState $vm Mirroring @{PortMirroring='Source'} @{PortMirroring='Source'} } catch { $mismatchCaught=$_.Exception.Message -match 'readback for PortMirroring differs' }
Assert $mismatchCaught 'post-write readback mismatch is rejected'
"PASS: $script:passed targeted mock assertions"



\r\n