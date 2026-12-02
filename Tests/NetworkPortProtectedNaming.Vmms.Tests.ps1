$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'EmbeddedHostScripts.ps1')
$source = [IO.File]::ReadAllText((Join-Path $repository 'NanaBox\HostCompute.cpp'))
$scripts = @(Get-EmbeddedHostScripts $source | Where-Object Name -eq 'VmmsManagementScript')
if ($scripts.Count -ne 1) { throw 'Could not extract the production VMMS script.' }
$tokens = $null
$parseErrors = $null
$scriptAst = [System.Management.Automation.Language.Parser]::ParseInput($scripts[0].Source, [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw "Production VMMS script parse failed: $($parseErrors.Message -join '; ')" }
$switches = @($scriptAst.FindAll({ param($node) $node -is [System.Management.Automation.Language.SwitchStatementAst] }, $true))
$clause = $null
foreach ($switchAst in $switches) {
    foreach ($candidate in $switchAst.Clauses) {
        $label = $candidate.Item1.SafeGetValue()
        if ($label -eq 'VmmsNicFeatures') { $clause = $candidate.Item2; break }
    }
    if ($clause) { break }
}
if (-not $clause) { throw 'Could not locate the production VmmsNicFeatures action.' }
$actionSource = ($clause.Statements | ForEach-Object { $_.Extent.Text }) -join [Environment]::NewLine
$action = [scriptblock]::Create($actionSource)
$script:checks = 0
function Assert([bool]$condition, [string]$message) {
    ++$script:checks
    if (-not $condition) { throw "ASSERT FAILED: $message" }
}
function Select-Device($items, $id, $kind) {
    if ($id -ne 'Nic:nic1' -or $kind -ne 'Nic') { throw 'Unexpected adapter identity selection.' }
    return $items[0]
}
function Set-VMNetworkAdapter {
    [CmdletBinding()]
    param($VMNetworkAdapter,[bool]$NotMonitoredInCluster,[string]$DeviceNaming,[switch]$Confirm)
    $script:setCalls.Add([pscustomobject]@{NotMonitoredInCluster=$NotMonitoredInCluster;DeviceNaming=$DeviceNaming})
    if ($script:corruptReadback) { $script:adapter.DeviceNaming = 'Unexpected' }
    else {
        $script:adapter.ClusterMonitored = -not $NotMonitoredInCluster
        $script:adapter.DeviceNaming = $DeviceNaming
    }
}
function Get-VMNetworkAdapter { param($VM) return $script:adapter }

$script:setCalls = [System.Collections.Generic.List[object]]::new()
$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$true;DeviceNaming='Off'}
$script:corruptReadback = $false
$a = [pscustomobject]@{DeviceId='Nic:nic1';ProtectedNetwork=$true;GuestDeviceNaming=$true}
& $action
Assert ($script:setCalls.Count -eq 1) 'normal operation sends exactly one setter call'
Assert ($script:setCalls[0].NotMonitoredInCluster -eq $false) 'ProtectedNetwork true maps to NotMonitoredInCluster false'
Assert ($script:setCalls[0].DeviceNaming -eq 'On') 'GuestDeviceNaming true maps to DeviceNaming On'
Assert ($script:adapter.ClusterMonitored -eq $true -and $script:adapter.DeviceNaming -eq 'On') 'success requires updated readback'

$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$false;DeviceNaming='On'}
$a = [pscustomobject]@{DeviceId='Nic:nic1';ProtectedNetwork=$false;GuestDeviceNaming=$false}
& $action
Assert ($script:setCalls.Count -eq 2) 'second normal operation sends setter call'
Assert ($script:setCalls[1].NotMonitoredInCluster -eq $true) 'ProtectedNetwork false maps to NotMonitoredInCluster true'
Assert ($script:setCalls[1].DeviceNaming -eq 'Off') 'GuestDeviceNaming false maps to DeviceNaming Off'
Assert ($script:adapter.ClusterMonitored -eq $false -and $script:adapter.DeviceNaming -eq 'Off') 'off values read back'

$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$true;DeviceNaming='Off'}
$a = [pscustomobject]@{DeviceId='Nic:nic1';ProtectedNetwork='true';GuestDeviceNaming=$true}
$before = $script:setCalls.Count
try { & $action; throw 'Expected non-Boolean request rejection.' } catch { if ($_.Exception.Message -eq 'Expected non-Boolean request rejection.') { throw } }
Assert ($script:setCalls.Count -eq $before) 'invalid request is rejected before setter call'

function Get-Command { return [pscustomobject]@{Parameters=@{NotMonitoredInCluster=@{}}} }
$a = [pscustomobject]@{DeviceId='Nic:nic1';ProtectedNetwork=$true;GuestDeviceNaming=$true}
$before = $script:setCalls.Count
try { & $action; throw 'Expected unsupported DeviceNaming preflight.' } catch { if ($_.Exception.Message -eq 'Expected unsupported DeviceNaming preflight.') { throw } }
Assert ($script:setCalls.Count -eq $before) 'missing cmdlet parameter is rejected before mutation'
function Get-Command { return [pscustomobject]@{Parameters=@{DeviceNaming=@{}}} }
try { & $action; throw 'Expected unsupported NotMonitoredInCluster preflight.' } catch { if ($_.Exception.Message -eq 'Expected unsupported NotMonitoredInCluster preflight.') { throw } }
Assert ($script:setCalls.Count -eq $before) 'missing inverse cmdlet parameter is rejected before mutation'
Remove-Item Function:\Get-Command

$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$null;DeviceNaming='Off'}
$before = $script:setCalls.Count
try { & $action; throw 'Expected readback capability preflight.' } catch { if ($_.Exception.Message -eq 'Expected readback capability preflight.') { throw } }
Assert ($script:setCalls.Count -eq $before) 'missing initial readback field is rejected before mutation'
$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$true}
try { & $action; throw 'Expected missing DeviceNaming readback preflight.' } catch { if ($_.Exception.Message -eq 'Expected missing DeviceNaming readback preflight.') { throw } }
Assert ($script:setCalls.Count -eq $before) 'missing DeviceNaming readback field is rejected before mutation'

$script:adapter = [pscustomobject]@{Id='nic1';ClusterMonitored=$true;DeviceNaming='Off'}
$script:corruptReadback = $true
$a = [pscustomobject]@{DeviceId='Nic:nic1';ProtectedNetwork=$true;GuestDeviceNaming=$true}
try { & $action; throw 'Expected mismatched readback failure.' } catch { if ($_.Exception.Message -eq 'Expected mismatched readback failure.') { throw } }
Assert ($script:setCalls.Count -eq ($before + 1)) 'setter is called once before mismatch is detected'

Write-Output "$script:checks checks passed; production VMMS action AST with fake cmdlets only."
