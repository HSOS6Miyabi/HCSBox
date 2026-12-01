[CmdletBinding()]
param([string]$OutputDirectory)

$ErrorActionPreference = 'Stop'
$repository = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    if ([string]::IsNullOrWhiteSpace($env:TEMP)) { throw 'TEMP is not set.' }
    $OutputDirectory = Join-Path $env:TEMP ('NanaBox-PortCim-' + [guid]::NewGuid().ToString('N'))
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

. (Join-Path $PSScriptRoot 'EmbeddedHostScripts.ps1')
$source = [IO.File]::ReadAllText((Join-Path $repository 'NanaBox\HostCompute.cpp'))
$embedded = @(Get-EmbeddedHostScripts $source | Where-Object Name -eq 'ConfigureOwnedEndpointPort')
if ($embedded.Count -ne 1) { throw 'The owned endpoint port script was not found.' }
$tokens = $null
$parseErrors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseInput($embedded[0].Source, [ref]$tokens, [ref]$parseErrors)
if ($parseErrors.Count) { throw "Embedded port script has parse errors: $($parseErrors.Message -join '; ')" }
$functionAst = $ast.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Invoke-OwnedEndpointPortFeatures' }, $true)
if (-not $functionAst) { throw 'Invoke-OwnedEndpointPortFeatures AST was not found.' }
. ([scriptblock]::Create($functionAst.Extent.Text))

$script:Checks = 0
$script:State = @{}
$script:Calls = [System.Collections.Generic.List[object]]::new()
$script:CorruptReadback = $false
$script:CorruptionConsumed = $false
$script:MissingReadbackProperty = ''
$script:MissingPropertyConsumed = $false
$script:DuplicateFeatureClass = ''
$script:FailMethod = ''
$script:FailOnce = $false
$script:FailOnCall = 0
$script:RenameCalls = [System.Collections.Generic.List[object]]::new()
$script:FeatureSchemas = @{
    Msvm_EthernetSwitchPortSecuritySettingData = @('AllowMacSpoofing','EnableDhcpGuard','EnableRouterGuard','MonitorMode','AllowTeaming')
    Msvm_EthernetSwitchPortVlanSettingData = @('OperationMode','AccessVlanId')
    Msvm_EthernetSwitchPortBandwidthSettingData = @('Reservation','Limit','Weight')
    Msvm_EthernetSwitchPortOffloadSettingData = @('VMQOffloadWeight','IPSecOffloadLimit')
}
$script:Allocation = @{ Kind='Allocation'; __PATH='FakeAllocation.Path' }
$script:Port = @{ Kind='Port'; __PATH='FakePort.Path' }
$script:Service = @{ Kind='Service'; __PATH='FakeService.Path' }

function Assert([bool]$Condition, [string]$Message) {
    ++$script:Checks
    if (-not $Condition) { throw "ASSERT FAILED: $Message" }
}

function New-FakeFeature([string]$Class, [hashtable]$Values, [string]$Path = '') {
    if (-not $Path) { $Path = 'FakeFeature.' + $Class }
    $properties = @{}
    $feature = @{ Class=$Class; Properties=$properties; __PATH=$Path }
    foreach ($name in $script:FeatureSchemas[$Class]) {
        $properties[$name] = @{ Name=$name }
        if ($Values.ContainsKey($name)) { $feature[$name] = $Values[$name] }
        else { $feature[$name] = $null }
    }
    return $feature
}

# Production seam 1: service and exact switch-port inventory.
function Get-PortWmi([string]$Class, [string]$Filter='') {
    if ($Class -eq 'Msvm_VirtualEthernetSwitchManagementService') { return $script:Service }
    if ($Class -eq 'Msvm_EthernetSwitchPort' -and $Filter -eq "ElementName='Test.Endpoint'") { return $script:Port }
    return
}

# Production seam 2: allocation and existing feature lookup, including a single
# controlled readback corruption to force the production rollback branch.
function Get-PortRelated($Object, [string]$Class) {
    if ($Object.Kind -eq 'Port' -and $Class -eq 'Msvm_EthernetPortAllocationSettingData') { return $script:Allocation }
    if ($Object.Kind -ne 'Allocation') { return }
    if ($script:DuplicateFeatureClass -eq $Class -and $script:State.ContainsKey($Class)) {
        $values = @{}
        foreach ($name in $script:FeatureSchemas[$Class]) { $values[$name] = $script:State[$Class][$name] }
        return @($script:State[$Class], (New-FakeFeature $Class $values 'Duplicate.Feature.Path'))
    }
    if ($script:MissingReadbackProperty -and -not $script:MissingPropertyConsumed -and $script:Calls.Count -gt 0 -and $script:State.ContainsKey($Class)) {
        $script:MissingPropertyConsumed = $true
        $values = @{}
        foreach ($name in $script:FeatureSchemas[$Class]) { $values[$name] = $script:State[$Class][$name] }
        $copy = New-FakeFeature $Class $values $script:State[$Class].__PATH
        $copy.Remove($script:MissingReadbackProperty)
        return $copy
    }
    if ($script:CorruptReadback -and -not $script:CorruptionConsumed -and $script:Calls.Count -gt 0 -and $script:State.ContainsKey($Class)) {
        $script:CorruptionConsumed = $true
        $copyValues = @{}
        foreach ($name in $script:FeatureSchemas[$Class]) { $copyValues[$name] = $script:State[$Class][$name] }
        $copyValues[$script:FeatureSchemas[$Class][0]] = -not [bool]$copyValues[$script:FeatureSchemas[$Class][0]]
        return (New-FakeFeature $Class $copyValues $script:State[$Class].__PATH)
    }
    if ($script:State.ContainsKey($Class)) { return $script:State[$Class] }
    return
}

# Production seam 3: provider feature instance construction.
function New-PortFeature([string]$Class) { return (New-FakeFeature $Class @{}) }

# Production seam 4: deterministic provider text used for Add/Modify and undo.
function Get-PortFeatureText($Feature) {
    $values = [ordered]@{}
    foreach ($name in $script:FeatureSchemas[$Feature.Class]) { $values[$name] = $Feature[$name] }
    return (ConvertTo-Json -InputObject @{ Class=$Feature.Class; Values=$values } -Depth 8 -Compress)
}

# Production seam 5: fake InvokeMethod semantics. No System.Management or WMI
# types are constructed; the map below is the isolated switch-port provider.
function Invoke-PortFeature([string]$Method, [string[]]$Features) {
    $record = [pscustomobject]@{ Method=$Method; Feature=$Features[0] }
    $script:Calls.Add($record)
    if ($script:FailOnce -and $Method -eq $script:FailMethod) { $script:FailOnce = $false; throw 'Injected provider failure.' }
    if ($script:FailOnCall -gt 0 -and $script:Calls.Count -eq $script:FailOnCall) { $script:FailOnCall = 0; throw 'Injected nth provider failure.' }
    if ($Method -in @('AddFeatureSettings','ModifyFeatureSettings')) {
        $decoded = ConvertFrom-Json -InputObject $Features[0]
        $values = @{}
        foreach ($name in $script:FeatureSchemas[$decoded.Class]) { $values[$name] = $decoded.Values.$name }
        $script:State[$decoded.Class] = New-FakeFeature $decoded.Class $values
    } elseif ($Method -eq 'RemoveFeatureSettings') {
        $target = @($script:State.Keys | Where-Object { $script:State[$_].__PATH -eq $Features[0] })
        if ($target.Count -ne 1) { throw "Fake provider cannot resolve remove path $($Features[0])" }
        $script:State.Remove($target[0])
    } else { throw "Unexpected production method $Method" }
}

function Reset-Fixtures {
    $script:State = @{}
    $script:Calls.Clear()
    $script:CorruptReadback = $false
    $script:CorruptionConsumed = $false
    $script:MissingReadbackProperty = ''
    $script:MissingPropertyConsumed = $false
    $script:DuplicateFeatureClass = ''
    $script:FailMethod = ''
    $script:FailOnce = $false
    $script:FailOnCall = 0
}

function Invoke-Test([object[]]$Features) {
    return (Invoke-OwnedEndpointPortFeatures @{ PortName='Test.Endpoint'; Features=$Features } | ConvertFrom-Json)
}

function Feature-Input([string]$Class, [hashtable]$Properties) {
    $list = @()
    foreach ($name in $Properties.Keys) {
        $value = $Properties[$name]
        $type = if ($value -is [bool]) { 'Boolean' } elseif ($value -is [byte]) { 'UInt8' } elseif ($value -is [uint16]) { 'UInt16' } elseif ($value -is [uint32]) { 'UInt32' } else { 'UInt64' }
        $list += [pscustomobject]@{ Name=$name; Type=$type; Value=$value }
    }
    return [pscustomobject]@{ Class=$Class; Properties=$list }
}

# Isolated VMMS rename seam: execute the production switch clause and production
# Select-Device/RequireName helpers with only Get-VMNetworkAdapter and Rename-
# VMNetworkAdapter replaced by in-memory NICs.
$vmmsScript = @(Get-EmbeddedHostScripts $source | Where-Object Name -eq 'VmmsManagementScript')
if ($vmmsScript.Count -ne 1) { throw 'The VMMS management script was not found.' }
$vmmsTokens = $null; $vmmsErrors = $null
$vmmsAst = [System.Management.Automation.Language.Parser]::ParseInput($vmmsScript[0].Source, [ref]$vmmsTokens, [ref]$vmmsErrors)
if ($vmmsErrors.Count) { throw "Embedded VMMS script has parse errors: $($vmmsErrors.Message -join '; ')" }
$requireNameAst = $vmmsAst.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'RequireName' }, $true)
$selectDeviceAst = $vmmsAst.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Select-Device' }, $true)
if (-not $requireNameAst -or -not $selectDeviceAst) { throw 'VMMS name validation or device-selection function AST was not found.' }
. ([scriptblock]::Create($requireNameAst.Extent.Text))
. ([scriptblock]::Create($selectDeviceAst.Extent.Text))
$renameSwitch = $vmmsAst.Find({ param($node) $node -is [System.Management.Automation.Language.SwitchStatementAst] -and $node.Condition.Extent.Text -eq '$a.Action' }, $true)
if (-not $renameSwitch) { throw 'VMMS action switch AST was not found.' }
$renameClause = @($renameSwitch.Clauses | Where-Object { $_.Item1.Extent.Text -eq "'VmmsNicRename'" })
if ($renameClause.Count -ne 1) { throw 'VmmsNicRename switch clause AST was not found.' }
$renameBody = [scriptblock]::Create(($renameClause[0].Item2.Statements | ForEach-Object { $_.Extent.Text }) -join [Environment]::NewLine)
$script:RenameNicInventory = @()
function Get-VMNetworkAdapter($VM) { return $script:RenameNicInventory }
function Rename-VMNetworkAdapter($VMNetworkAdapter, [string]$NewName, [bool]$Confirm) {
    $script:RenameCalls.Add([pscustomobject]@{ Adapter=$VMNetworkAdapter; NewName=$NewName; Confirm=$Confirm })
    $VMNetworkAdapter.Name = $NewName
}

$securityClass = 'Msvm_EthernetSwitchPortSecuritySettingData'
$vlanClass = 'Msvm_EthernetSwitchPortVlanSettingData'
$bandwidthClass = 'Msvm_EthernetSwitchPortBandwidthSettingData'
$securityValues = @{ AllowMacSpoofing=$true; EnableDhcpGuard=$true; EnableRouterGuard=$false; MonitorMode=[byte]2; AllowTeaming=$true }
$vlanValues = @{ OperationMode=[uint32]1; AccessVlanId=[uint16]42 }
$bandwidthValues = @{ Reservation=[uint64]1000000; Limit=[uint64]8000000; Weight=[uint64]0 }

try {
    # Add path: absent feature classes are constructed and added, then read back.
    Reset-Fixtures
    $added = Invoke-Test @((Feature-Input $securityClass $securityValues), (Feature-Input $vlanClass $vlanValues))
    Assert $added.Success 'Add returns verified success'
    Assert (($script:Calls.Method -join ',') -eq 'AddFeatureSettings,AddFeatureSettings') 'Add calls provider once for each absent feature'
    Assert $script:State[$securityClass].AllowMacSpoofing 'Add state includes security values'
    Assert ([int]$script:State[$vlanClass].AccessVlanId -eq 42) 'Add state includes VLAN value'

    # Modify path: preexisting setting data is modified, not added.
    Reset-Fixtures
    $oldSecurity = @{ AllowMacSpoofing=$false; EnableDhcpGuard=$false; EnableRouterGuard=$false; MonitorMode=[byte]0; AllowTeaming=$false }
    $script:State[$securityClass] = New-FakeFeature $securityClass $oldSecurity 'Original.Security.Path'
    $modified = Invoke-Test @((Feature-Input $securityClass $securityValues))
    Assert $modified.Success 'Modify returns verified success'
    Assert ($script:Calls[0].Method -eq 'ModifyFeatureSettings') 'Existing feature selects ModifyFeatureSettings'
    Assert $script:State[$securityClass].AllowMacSpoofing 'Modify applied desired value'

    # Remove path: null Properties removes an existing VLAN and readback checks absence.
    Reset-Fixtures
    $script:State[$vlanClass] = New-FakeFeature $vlanClass $vlanValues 'Original.Vlan.Path'
    $removed = Invoke-Test @([pscustomobject]@{ Class=$vlanClass; Properties=$null })
    Assert $removed.Success 'Remove returns verified untagged state'
    Assert ($script:Calls.Count -eq 1 -and $script:Calls[0].Method -eq 'RemoveFeatureSettings') 'Null feature selects RemoveFeatureSettings'
    Assert (-not $script:State.ContainsKey($vlanClass)) 'Removed VLAN is absent from provider state'

    # Readback path: modified data is returned in normalized JSON.
    Reset-Fixtures
    $script:State[$bandwidthClass] = New-FakeFeature $bandwidthClass @{ Reservation=[uint64]0; Limit=[uint64]0; Weight=[uint64]0 }
    $readback = Invoke-Test @((Feature-Input $bandwidthClass $bandwidthValues))
    Assert $readback.Success 'Readback returns success'
    Assert ([uint64]$readback.Features.$bandwidthClass.Reservation -eq 1000000) 'Readback returns verified Reservation'
    Assert ([uint64]$readback.Features.$bandwidthClass.Limit -eq 8000000) 'Readback returns verified Limit'

    # Rollback path: corrupted post-write readback throws and restores prior state.
    Reset-Fixtures
    $script:State[$securityClass] = New-FakeFeature $securityClass $oldSecurity 'Original.Security.Path'
    $script:CorruptReadback = $true
    $failed = $false
    try { $null = Invoke-Test @((Feature-Input $securityClass $securityValues)) } catch { $failed = $true }
    Assert $failed 'Mismatched readback fails closed'
    Assert $script:CorruptionConsumed 'Readback mismatch was injected'
    Assert ($script:State[$securityClass].AllowMacSpoofing -eq $oldSecurity.AllowMacSpoofing) 'Rollback restored prior security state'
    Assert (($script:Calls.Method -join ',') -eq 'ModifyFeatureSettings,ModifyFeatureSettings') 'Rollback modifies the existing feature back'

    # Missing-property readback is rejected and rolls back the attempted change.
    Reset-Fixtures
    $script:State[$securityClass] = New-FakeFeature $securityClass $oldSecurity 'Original.Security.Path'
    $script:MissingReadbackProperty = 'EnableRouterGuard'
    $failed = $false
    try { $null = Invoke-Test @((Feature-Input $securityClass $securityValues)) } catch { $failed = $true }
    Assert $failed 'Missing readback property fails closed'
    Assert $script:MissingPropertyConsumed 'Missing readback field was injected'
    Assert ($script:State[$securityClass].EnableRouterGuard -eq $oldSecurity.EnableRouterGuard) 'Missing-field failure restores prior state'
    Assert ($script:Calls.Count -eq 2 -and $script:Calls[1].Method -eq 'ModifyFeatureSettings') 'Missing-field rollback modifies original feature'

    # Duplicate related feature instances are rejected during preflight.
    Reset-Fixtures
    $script:State[$securityClass] = New-FakeFeature $securityClass $oldSecurity 'Original.Security.Path'
    $script:DuplicateFeatureClass = $securityClass
    $failed = $false
    try { $null = Invoke-Test @((Feature-Input $securityClass $securityValues)) } catch { $failed = $true }
    Assert $failed 'Duplicate CIM feature fails closed'
    Assert ($script:Calls.Count -eq 0) 'Duplicate preflight performs no provider mutation'

    # A failure on the third provider call rolls back earlier successful adds.
    Reset-Fixtures
    $script:FailOnCall = 3
    $failed = $false
    try {
        $null = Invoke-Test @((Feature-Input $securityClass $securityValues), (Feature-Input $vlanClass $vlanValues), (Feature-Input $bandwidthClass $bandwidthValues))
    } catch { $failed = $true }
    Assert $failed 'Nth provider call failure is propagated'
    Assert ($script:State.Count -eq 0) 'Nth provider failure removes earlier successful additions'
    Assert (($script:Calls.Method -join ',') -eq 'AddFeatureSettings,AddFeatureSettings,AddFeatureSettings,RemoveFeatureSettings,RemoveFeatureSettings') 'Nth failure rolls back in reverse attempted order'

    # Production VMMS rename clause passes the validated trimmed name and exact NIC.
    $script:RenameNicInventory = @([pscustomobject]@{ Id='nic1'; Name='Original NIC' })
    $script:RenameCalls.Clear()
    $vm = [pscustomobject]@{ Id='test-vm' }
    $a = [pscustomobject]@{ DeviceId='Nic:nic1'; Name='  Renamed NIC  ' }
    & $renameBody
    Assert ($script:RenameCalls.Count -eq 1) ('VMMS rename invokes Hyper-V exactly once; observed ' + $script:RenameCalls.Count)
    Assert ($script:RenameCalls[0].NewName -eq 'Renamed NIC') 'VMMS rename trims and passes the requested name'
    Assert (-not $script:RenameCalls[0].Confirm) 'VMMS rename disables confirmation for its explicit action'
    Assert ([object]::ReferenceEquals($script:RenameCalls[0].Adapter, $script:RenameNicInventory[0])) 'VMMS rename targets the selected NIC object'
    $script:RenameCalls.Clear()
    $a.Name = '   '
    $failed = $false
    try { & $renameBody } catch { $failed = $true }
    Assert $failed 'VMMS rename rejects blank names'
    Assert ($script:RenameCalls.Count -eq 0) 'Invalid VMMS name makes no Hyper-V call'

    Write-Output "Port CIM/VMMS PowerShell mock passed: $script:Checks assertions; AST extracted production functions; no WMI or host APIs used."
} catch {
    [Console]::Error.WriteLine($_.Exception.ToString())
    exit 1
}
