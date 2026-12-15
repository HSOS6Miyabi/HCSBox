# Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
$ErrorActionPreference='Stop'
$text=Get-Content -LiteralPath (Join-Path (Split-Path -Parent $PSScriptRoot) 'GuestTool/GuestIPv4Configuration.h') -Raw
$m=[regex]::Match($text,'constexpr std::string_view WINDOWS_GUEST_IPV4=R"NANABOX\((.*?)\)NANABOX";','Singleline')
if(!$m.Success){throw 'Production Windows IPv4 script not found'}
$tokens=$null; $errors=$null
$ast=[Management.Automation.Language.Parser]::ParseInput($m.Groups[1].Value,[ref]$tokens,[ref]$errors)
if($errors.Count){throw ($errors -join '; ')}
foreach($fn in $ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]},$false)){
  Invoke-Expression $fn.Extent.Text
}
function Check($ok,[string]$message){
  $script:checks++
  if(!$ok){throw "FAIL: $message"}
}
function CaptureError($operation){try{& $operation | Out-Null; return ''}catch{return $_.Exception.Message}}
$script:checks=0
$script:r=@{AdapterMac='021122334455';AdapterName='44111111-2222-3333-4444-555555555555'}
$script:matching=@([pscustomobject]@{MacAddress='02-11-22-33-44-55';InterfaceGuid='{44111111-2222-3333-4444-555555555555}';ifIndex=91})
$script:mode='Disabled'
$script:addrs=@([pscustomobject]@{IPAddress='192.168.8.2';PrefixLength=24;PrefixOrigin='Manual';SuffixOrigin='Manual';AddressState='Preferred';SkipAsSource=$false})
$script:routes=@([pscustomobject]@{NextHop='192.168.8.1';RouteMetric=11;Protocol='NetMgmt';Publish='No'})
$script:dns='1.1.1.1,8.8.8.8'
function Get-NetAdapter {param([switch]$IncludeHidden) $script:matching}
function Scoped($index,$family){if($index -ne 91 -or $family -ne 'IPv4'){throw 'Unscoped IPv4 query'}}
function Get-NetIPInterface {param($InterfaceIndex,$AddressFamily,$PolicyStore,$ErrorAction) Scoped $InterfaceIndex $AddressFamily; [pscustomobject]@{Dhcp=$script:mode}}
function Get-NetIPAddress {param($InterfaceIndex,$AddressFamily,$PolicyStore,$ErrorAction) Scoped $InterfaceIndex $AddressFamily; $script:addrs}
function Get-NetRoute {
  param($InterfaceIndex,$AddressFamily,$PolicyStore,$DestinationPrefix,$ErrorAction)
  Scoped $InterfaceIndex $AddressFamily
  if($DestinationPrefix -ne '0.0.0.0/0'){throw 'Unscoped route query'}
  $script:routes
}
function Get-ItemProperty {
  param($LiteralPath,$ErrorAction)
  if($LiteralPath -notlike '*{44111111-2222-3333-4444-555555555555}'){throw 'Unscoped registry read'}
  [pscustomobject]@{NameServer=$script:dns}
}
function Get-DnsClientServerAddress {
  param($InterfaceIndex,$AddressFamily,$ErrorAction)
  Scoped $InterfaceIndex $AddressFamily
  [pscustomobject]@{ServerAddresses=@('1.1.1.1','8.8.8.8')}
}
function Start-Sleep {param($Milliseconds)}
$before=Read-IPv4Profile
Check ($before.Mask -ceq '255.255.255.0' -and $before.GatewayMetric -eq 11 -and (@($before.DnsServers)-join ',') -ceq '1.1.1.1,8.8.8.8') 'typed static rollback snapshot'
$script:commands=@()
$script:failOnce=$false
$script:failAll=$false
$script:replaceOnFailure=$false
function Native-IPv4([string[]]$Arguments) {
  $null=Resolve-IPv4Adapter
  $script:commands+=($Arguments -join ' ')
  if($script:failAll -or ($script:failOnce -and $Arguments[1] -eq 'dnsservers')){
    $script:failOnce=$false
    if($script:replaceOnFailure){$script:matching[0].InterfaceGuid='{11111111-2222-3333-4444-555555555555}'}
    throw 'Mock native stage failure'
  }
}
$target=@{Mode='Static';Address='192.168.8.4';PrefixLength=24;Mask='255.255.255.0';Gateway='192.168.8.1';GatewayMetric=$null;DnsServers=@()}
$script:failOnce=$true
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'verified after rollback' -and $script:commands.Count -eq 5 -and
   $script:commands[2] -match 'address=192.168.8.2.*gwmetric=11' -and
   $script:commands[3] -match 'dnsservers.*address=1.1.1.1' -and $script:commands[4] -match 'address=8.8.8.8.*index=2') 'partial DNS failure restores exact original static configuration'
$script:commands=@()
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'readback disagrees' -and $err -match 'verified after rollback' -and $script:commands.Count -eq 5) 'readback mismatch attempts one rollback'
$script:commands=@()
$script:failAll=$true
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'rollback could not be verified' -and $script:commands.Count -eq 2) 'failed rollback is reported as uncertain'
$script:failAll=$false
$script:commands=@()
$script:addrs+=$script:addrs[0]
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'one matching ordinary' -and $script:commands.Count -eq 0) 'multi-static preimage rejected before mutation'
$script:addrs=@($script:addrs[0])
$script:routes[0].NextHop='192.168.10.1'
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'Off-link default gateway' -and $script:commands.Count -eq 0) 'off-link gateway fails preflight rather than attempting unverified restoration'
$script:routes[0].NextHop='192.168.8.1'
$script:addrs=@()
$script:routes=@()
$script:dns=''
$script:mode='Enabled'
$script:failOnce=$true
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'verified after rollback' -and $script:commands.Count -eq 4 -and
    $script:commands[2] -eq 'set address source=dhcp store=persistent' -and
    $script:commands[3] -eq 'set dnsservers source=dhcp') 'rollback restores DHCP mode and automatic DNS without requiring a lease'
$script:commands=@()
$target=@{Mode='Dhcp';Address='';PrefixLength=0;Mask='';Gateway='';GatewayMetric=$null;DnsServers=@()}
$res=Invoke-IPv4Transaction $target
Check ($res.Mode -eq 'Dhcp' -and $script:commands.Count -eq 2) 'DHCP success does not require a lease'
$script:commands=@()
$script:failOnce=$true
$script:replaceOnFailure=$true
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'rollback could not be verified' -and $script:commands.Count -eq 2) 'identity loss mid-update never writes rollback to replacement adapter'
$script:replaceOnFailure=$false
$script:commands=@()
$script:matching[0].InterfaceGuid='{11111111-2222-3333-4444-555555555555}'
$err=CaptureError {Invoke-IPv4Transaction $target}
Check ($err -match 'identity changed' -and $script:commands.Count -eq 0) 'changed selected GUID blocks any write'
"Windows guest IPv4 rollback: $script:checks checks"
