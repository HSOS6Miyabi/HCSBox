$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'EmbeddedHostScripts.ps1')
$source = [IO.File]::ReadAllText((Join-Path $repoRoot 'NanaBox\HostCompute.cpp'))
$management = @(Get-EmbeddedHostScripts $source | Where-Object Name -eq 'ManagementScript')
if ($management.Count -ne 1) { throw 'Expected the production ManagementScript.' }
$tokens = $null
$parseErrors = $null
$ast = [Management.Automation.Language.Parser]::ParseInput($management[0].Source,[ref]$tokens,[ref]$parseErrors)
if ($parseErrors.Count) { throw ('Embedded script parse failed: ' + $parseErrors[0].Message) }
$definitions = @($ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]},$true))

function Get-ProductionFunctionText([string]$Name) {
    $matches = @($definitions | Where-Object Name -eq $Name)
    if ($matches.Count -ne 1) { throw "Expected one production function definition: $Name" }
    return $matches[0].Extent.Text
}
function Assert-That([bool]$Condition,[string]$Message) {
    if (-not $Condition) { throw "Host recovery mock failed: $Message" }
}

. ([scriptblock]::Create((Get-ProductionFunctionText 'RepairExternalHostPath')))
. ([scriptblock]::Create((Get-ProductionFunctionText 'WriteNetworkRecoveryReceipt')))
. ([scriptblock]::Create((Get-ProductionFunctionText 'CloseNetworkRecoveryWatchdog')))

# Every network cmdlet that can write from RepairExternalHostPath is shadowed by
# an in-memory function. This fixture never starts the watchdog or calls Hyper-V.
$script:Calls = [System.Collections.Generic.List[object]]::new()
$script:Switches = @()
$script:VmNics = @()
$script:Interfaces = @()
$script:Bindings = @()
$script:Addresses = @()
$script:Routes = @()
$script:DnsRecords = @()
function Record-Mock([string]$Name,[hashtable]$Arguments) {
    $null = $script:Calls.Add([pscustomobject]@{Name=$Name;Arguments=$Arguments})
}
function Get-VMSwitch { [CmdletBinding()] param(); return @($script:Switches) }
function Get-VMNetworkAdapter { [CmdletBinding()] param([switch]$ManagementOS); return @($script:VmNics) }
function Set-VMSwitch { [CmdletBinding()] param($VMSwitch,[bool]$AllowManagementOS,[switch]$Confirm); Record-Mock 'Set-VMSwitch' @{Id=$VMSwitch.Id;AllowManagementOS=$AllowManagementOS} }
function Get-NetAdapter { [CmdletBinding()] param([switch]$IncludeHidden); return @($script:Interfaces) }
function Get-NetAdapterBinding { [CmdletBinding()] param([string]$Name,[switch]$AllBindings,[switch]$IncludeHidden); return @($script:Bindings) }
function Set-NetAdapterBinding { [CmdletBinding()] param($InputObject,[bool]$Enabled,[switch]$Confirm); Record-Mock 'Set-NetAdapterBinding' @{ComponentID=$InputObject.ComponentID;Enabled=$Enabled} }
function Get-NetIPAddress { [CmdletBinding()] param([uint32]$InterfaceIndex); return @($script:Addresses | Where-Object InterfaceIndex -eq $InterfaceIndex) }
function New-NetIPAddress { [CmdletBinding()] param([uint32]$InterfaceIndex,[string]$IPAddress,[byte]$PrefixLength,[bool]$SkipAsSource); Record-Mock 'New-NetIPAddress' @{InterfaceIndex=$InterfaceIndex;IPAddress=$IPAddress;PrefixLength=$PrefixLength;SkipAsSource=$SkipAsSource} }
function Set-NetIPAddress { [CmdletBinding()] param($InputObject,[byte]$PrefixLength,[bool]$SkipAsSource); Record-Mock 'Set-NetIPAddress' @{IPAddress=$InputObject.IPAddress;PrefixLength=$PrefixLength;SkipAsSource=$SkipAsSource}; $InputObject.PrefixLength=$PrefixLength; $InputObject.SkipAsSource=$SkipAsSource }
function Get-NetRoute { [CmdletBinding()] param([uint32]$InterfaceIndex); return @($script:Routes | Where-Object InterfaceIndex -eq $InterfaceIndex) }
function New-NetRoute { [CmdletBinding()] param([uint32]$InterfaceIndex,[string]$DestinationPrefix,[string]$NextHop,[uint32]$RouteMetric); Record-Mock 'New-NetRoute' @{InterfaceIndex=$InterfaceIndex;DestinationPrefix=$DestinationPrefix;NextHop=$NextHop;RouteMetric=$RouteMetric} }
function Set-NetRoute { [CmdletBinding()] param($InputObject,[uint32]$RouteMetric); Record-Mock 'Set-NetRoute' @{DestinationPrefix=$InputObject.DestinationPrefix;NextHop=$InputObject.NextHop;RouteMetric=$RouteMetric}; $InputObject.RouteMetric=$RouteMetric }
function Set-NetIPInterface { [CmdletBinding()] param([uint32]$InterfaceIndex,[string]$AddressFamily,[string]$Dhcp); Record-Mock 'Set-NetIPInterface' @{InterfaceIndex=$InterfaceIndex;AddressFamily=$AddressFamily;Dhcp=$Dhcp} }
function Get-DnsClientServerAddress { [CmdletBinding()] param([uint32]$InterfaceIndex,[string]$AddressFamily); return @($script:DnsRecords | Where-Object AddressFamily -eq $AddressFamily) }
function Set-DnsClientServerAddress { [CmdletBinding()] param($InputObject,[string[]]$ServerAddresses,[switch]$ResetServerAddresses); Record-Mock 'Set-DnsClientServerAddress' @{AddressFamily=$InputObject.AddressFamily;Servers=$ServerAddresses;Reset=[bool]$ResetServerAddresses} }
function Start-Sleep { [CmdletBinding()] param([int]$Milliseconds,[int]$Seconds) }

$networkWriters = @('Set-VMSwitch','Set-NetAdapterBinding','New-NetIPAddress','Set-NetIPAddress','New-NetRoute','Set-NetRoute','Set-NetIPInterface','Set-DnsClientServerAddress')
foreach ($name in $networkWriters) {
    Assert-That ($null -ne (Get-Command $name -CommandType Function -ErrorAction SilentlyContinue)) "writer $name is intercepted by a mock"
}

$switchId = [guid]'22222222-2222-2222-2222-222222222222'
$target = [pscustomobject]@{
    Name='vEthernet (Mock)'; ifIndex=77
    InterfaceGuid=[guid]'33333333-3333-3333-3333-333333333333'
    InterfaceDescription='Hyper-V Virtual Ethernet Adapter'; MacAddress='02-00-00-00-00-01'
}
$script:Interfaces = @($target)
$script:VmNics = @([pscustomobject]@{SwitchId=$switchId;MacAddress='020000000001'})
$script:Bindings = @([pscustomobject]@{Name=$target.Name;ComponentID='ms_tcpip';Enabled=$true})
$script:Addresses = @([pscustomobject]@{InterfaceIndex=77;IPAddress='192.0.2.10';PrefixLength=23;SkipAsSource=$true})
$script:Routes = @([pscustomobject]@{InterfaceIndex=77;DestinationPrefix='198.51.100.0/24';NextHop='192.0.2.1';RouteMetric=999})
$script:DnsRecords = @([pscustomobject]@{AddressFamily='IPv4';ServerAddresses=@('192.0.2.53')})
$snapshot = @{
    SwitchName='NanaBox.Managed.Mock'
    Descriptions=@('Mock Ethernet A','Mock Ethernet B','Mock Ethernet C')
    Members=@()
    Bindings=@([pscustomobject]@{ComponentID='ms_tcpip';Enabled=$true})
    Addresses=@([pscustomobject]@{IPAddress='192.0.2.10';PrefixLength=24;SkipAsSource=$false})
    Routes=@([pscustomobject]@{DestinationPrefix='198.51.100.0/24';NextHop='192.0.2.1';RouteMetric=25})
    Families=@([pscustomobject]@{AddressFamily='IPv4';Dhcp='Disabled'})
    DnsFamilies=@([pscustomobject]@{AddressFamily='IPv4';Servers=@('192.0.2.53')})
}

# A partial same-name SET switch is rejected before any network writer runs.
$script:Switches = @([pscustomobject]@{
    Id=$switchId; Name=$snapshot.SwitchName; SwitchType='External'
    NetAdapterInterfaceDescriptions=@('Mock Ethernet A','Mock Ethernet B')
})
$script:Calls.Clear()
$gateThrew = $false
try { RepairExternalHostPath $snapshot } catch { $gateThrew = $_.Exception.Message -like '*identity changed*' }
Assert-That $gateThrew 'partial uplink membership is rejected by the production identity gate'
Assert-That (@($script:Calls | Where-Object Name -in $networkWriters).Count -eq 0) 'the partial-set path performs zero network writes'

# Same address and route keys with changed attributes are corrected in memory.
$script:Switches = @([pscustomobject]@{
    Id=$switchId; Name=$snapshot.SwitchName; SwitchType='External'
    NetAdapterInterfaceDescriptions=@('Mock Ethernet A','Mock Ethernet B','Mock Ethernet C')
})
$script:Calls.Clear()
RepairExternalHostPath $snapshot
$setAddress = @($script:Calls | Where-Object Name -eq 'Set-NetIPAddress')
$setRoute = @($script:Calls | Where-Object Name -eq 'Set-NetRoute')
Assert-That ($setAddress.Count -eq 1) 'a same-IP prefix/SkipAsSource mismatch calls Set-NetIPAddress once'
Assert-That ($setAddress[0].Arguments.PrefixLength -eq 24 -and $setAddress[0].Arguments.SkipAsSource -eq $false) 'address repair uses snapshot attributes'
Assert-That ($script:Addresses[0].PrefixLength -eq 24 -and $script:Addresses[0].SkipAsSource -eq $false) 'mock address reaches snapshot attributes'
Assert-That ($setRoute.Count -eq 1) 'a same route key with a different metric calls Set-NetRoute once'
Assert-That ($setRoute[0].Arguments.RouteMetric -eq 25 -and $script:Routes[0].RouteMetric -eq 25) 'mock route reaches snapshot metric'
Assert-That (@($script:Calls | Where-Object Name -in @('New-NetIPAddress','New-NetRoute')).Count -eq 0) 'existing address and route are corrected without duplicate creation'

# Exercise receipt ACL construction under a redirected temp root. Elevated
# Windows PowerShell can also create and inspect the temp directory; other
# tokens/runtimes inspect the exact production ACL object without writing it.
$tempRoot = Join-Path ([IO.Path]::GetTempPath()) ('NanaBoxRecoveryMock-' + [guid]::NewGuid().ToString('N'))
$mockProgramData = Join-Path $tempRoot 'mock-program-data'
$writerPath = Join-Path $tempRoot 'writer'
$receiptPath = $null
try {
    [void][IO.Directory]::CreateDirectory($tempRoot)
    [void][IO.Directory]::CreateDirectory($mockProgramData)
    [void][IO.Directory]::CreateDirectory($writerPath)
    $script:MockProgramData = $mockProgramData
    $createText = (Get-ProductionFunctionText 'NewNetworkRecoveryReceipt').Replace(
        "[Environment]::GetFolderPath('CommonApplicationData')", '$script:MockProgramData')
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if ($PSVersionTable.PSEdition -eq 'Desktop' -and $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        . ([scriptblock]::Create($createText))
        $receiptPath = NewNetworkRecoveryReceipt
        $receiptAcl = Get-Acl -LiteralPath $receiptPath
        $aclResult = 'created and verified on the temp path'
    } else {
        $createMarker = '    $directory = [IO.Directory]::CreateDirectory($path,$acl)'
        $createIndex = $createText.IndexOf($createMarker,[StringComparison]::Ordinal)
        if ($createIndex -lt 0) { throw 'Production receipt ACL creation marker changed.' }
        $createText = $createText.Substring(0,$createIndex) + '    return $acl' + [Environment]::NewLine + '}'
        . ([scriptblock]::Create($createText))
        $receiptAcl = NewNetworkRecoveryReceipt
        $aclResult = 'production ACL descriptor inspected in memory; no protected directory created'
    }
    $rules = @($receiptAcl.GetAccessRules($true,$true,[Security.Principal.SecurityIdentifier]))
    $allowed = @($rules | Where-Object AccessControlType -eq Allow)
    $allowedSids = @($allowed | ForEach-Object { $_.IdentityReference.Value } | Sort-Object -Unique)
    Assert-That $receiptAcl.AreAccessRulesProtected 'receipt directory disables inherited ACLs'
    Assert-That (@($allowedSids | Where-Object { $_ -notin @('S-1-5-18','S-1-5-32-544') }).Count -eq 0) 'receipt DACL grants no extra allow principals'
    Assert-That (@($allowedSids | Where-Object { $_ -in @('S-1-5-18','S-1-5-32-544') }).Count -eq 2) 'receipt DACL grants SYSTEM and Administrators'
    Assert-That (@($rules | Where-Object AccessControlType -eq Deny).Count -eq 0) 'receipt DACL contains no deny rules'
    if ($receiptPath) { Assert-That ((Split-Path -Leaf $receiptPath) -match '^NanaBox\.NetworkRecovery\.[0-9a-f]{32}$') 'receipt directory name is GUID-scoped' }

    # Write receipt contents only in an ordinary temp directory; never weaken
    # or write into the protected folder.
    WriteNetworkRecoveryReceipt $writerPath 'caller' 'prepared'
    WriteNetworkRecoveryReceipt $writerPath 'caller' 'recovered'
    WriteNetworkRecoveryReceipt $writerPath 'watchdog' 'unresolved'
    $files = @(Get-ChildItem -LiteralPath $writerPath -File)
    Assert-That ($files.Count -eq 2) 'atomic updates leave one file per actor and no temporary files'
    $callerText = [IO.File]::ReadAllText((Join-Path $writerPath 'caller.json'))
    $watchdogText = [IO.File]::ReadAllText((Join-Path $writerPath 'watchdog.json'))
    $caller = $callerText | ConvertFrom-Json
    $watchdog = $watchdogText | ConvertFrom-Json
    $fields = @($caller.PSObject.Properties.Name | Sort-Object)
    Assert-That (($fields -join ',') -eq 'Actor,Status,UpdatedUtc,Version') 'receipt contains only status metadata fields'
    Assert-That ($caller.Actor -eq 'caller' -and $caller.Status -eq 'recovered' -and $caller.Version -eq 1) 'caller update replaces the prior status'
    Assert-That ($watchdog.Actor -eq 'watchdog' -and $watchdog.Status -eq 'unresolved') 'watchdog status uses its own actor file'
    Assert-That (($callerText + $watchdogText) -notmatch '192\.0\.2\.10|198\.51\.100\.0/24|Mock Ethernet') 'receipt output excludes address, route, and adapter snapshot data'

    Write-Output 'PASS: embedded production recovery gate rejects partial uplinks with zero network writes'
    Write-Output 'PASS: embedded production recovery sets address prefix/SkipAsSource and route metric through mocks'
    Write-Output 'PASS: receipt writer atomically keeps status-only caller/watchdog files in tempdir'
    Write-Output ('Receipt ACL exercise: ' + $aclResult)
} finally {
    # Do not change the protected ACL. Deleting the empty child may be allowed
    # by the temp parent; if not, report the exact temp path for cleanup.
    if ($receiptPath -and (Test-Path -LiteralPath $receiptPath)) {
        try { Remove-Item -LiteralPath $receiptPath -Force -ErrorAction Stop } catch {}
    }
    if (Test-Path -LiteralPath $tempRoot) {
        try { Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction Stop }
        catch { Write-Output ('TEMP CLEANUP NOTE: ' + $tempRoot) }
    }
}

# Exercise the production cleanup's exited-worker branch with mock task objects.
$script:DisposeCalls = 0
$script:DrainCalls = 0
$fakeProcess = [pscustomobject]@{HasExited=$true}
$fakeProcess | Add-Member -MemberType ScriptMethod -Name Dispose -Value { $script:DisposeCalls++ }
$fakeAwaiter = [pscustomobject]@{}
$fakeAwaiter | Add-Member -MemberType ScriptMethod -Name GetResult -Value { $script:DrainCalls++; return 'synthetic stream' }
$fakeStream = [pscustomobject]@{}
$fakeStream | Add-Member -MemberType ScriptMethod -Name GetAwaiter -Value { return $script:FakeAwaiter }
$script:FakeAwaiter = $fakeAwaiter
CloseNetworkRecoveryWatchdog ([pscustomobject]@{Process=$fakeProcess;Output=$fakeStream;Error=$fakeStream})
Assert-That ($script:DisposeCalls -eq 1) 'watchdog wrapper is disposed after exit'
Assert-That ($script:DrainCalls -eq 2) 'watchdog close drains both mock stdout and stderr tasks'
Write-Output 'PASS: watchdog close routine drains both synthetic stdout/stderr streams'
