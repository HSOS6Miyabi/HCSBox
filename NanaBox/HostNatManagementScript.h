#pragma once
namespace NanaBox::HostNatDhcp
{
// Appends to the established elevated RunHostScript envelope ($a contains JSON).
// The caller validates Settings::Parse before invoking Create or Update.
inline constexpr wchar_t ManagementScript[] = LR"PS(
$root='HKLM:\SOFTWARE\NanaBox\HostNatDhcp'
function AssertProtectedKey($key) {
 # Access is enforced by Windows. Do not reject a usable portable installation
 # merely because its registry owner is the installing user.
 $null=Get-Item -LiteralPath $key -ErrorAction Stop
}
function ProtectKey($key) {
 $acl=New-Object System.Security.AccessControl.RegistrySecurity
 $acl.SetAccessRuleProtection($true,$false)
 foreach($sidText in @('S-1-5-18','S-1-5-32-544')) { $sid=New-Object System.Security.Principal.SecurityIdentifier($sidText); $rule=New-Object System.Security.AccessControl.RegistryAccessRule($sid,'FullControl','ContainerInherit','None','Allow'); $acl.AddAccessRule($rule) }
 $readers=New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-545'); $readRule=New-Object System.Security.AccessControl.RegistryAccessRule($readers,'ReadKey','ContainerInherit','None','Allow'); $acl.AddAccessRule($readRule)
 $acl.SetOwner((New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-544'))); Set-Acl -LiteralPath $key -AclObject $acl
}
function SaveRecord($r) { $parent=Split-Path $root; if(Test-Path $parent){AssertProtectedKey $parent}else{$null=New-Item -Path $parent -Force}; if(Test-Path $root){AssertProtectedKey $root}; $null=New-Item -Path $root -Force; ProtectKey $root; $key=Join-Path $root $r.Id; if(Test-Path $key){AssertProtectedKey $key}; $null=New-Item -Path $key -Force; ProtectKey $key; Set-ItemProperty -LiteralPath $key -Name Record -Value ($r|ConvertTo-Json -Depth 20 -Compress) }
function ReadRecord($id) { $g=[guid]::Parse($id); $key=Join-Path $root $g.ToString('D'); AssertProtectedKey (Split-Path $root); AssertProtectedKey $root; AssertProtectedKey $key; $r=(Get-ItemProperty -LiteralPath $key -Name Record -ErrorAction Stop).Record|ConvertFrom-Json; if($r.Id-ne$g.ToString('D')){throw 'Ownership journal mismatch'}; foreach($key in @('OwnsSwitch','OwnsNat')){if(-not$r.PSObject.Properties[$key]){$r|Add-Member -NotePropertyName $key -NotePropertyValue $true}};if(-not$r.PSObject.Properties['NatCidr']){$r|Add-Member -NotePropertyName NatCidr -NotePropertyValue $r.Cidr}; FirewallFields $r; return $r }
function OwnedSwitch($r) {
 $s=Get-VMSwitch -Id ([guid]$r.SwitchId) -ErrorAction Stop
 if($s.SwitchType-ne'Internal'-or$s.Name-eq'Default Switch'){throw 'Owned Internal switch identity changed'}
 $v=@(Get-VMNetworkAdapter -ManagementOS -SwitchName $s.Name -ErrorAction Stop)
 $n=@(Get-NetAdapter -IncludeHidden|Where-Object {$_.InterfaceGuid.ToString('D')-eq$r.InterfaceGuid})
 if($n.Count-ne1){throw 'Owned host interface identity changed'}
 $mac=$n[0].MacAddress.Replace('-','')
 if(@($v|Where-Object {$_.MacAddress.Replace('-','')-eq$mac}).Count-ne1){throw 'Recorded host interface is not a unique management adapter on the selected switch'}
 $r.SwitchName=$s.Name
 $addresses=@(Get-NetIPAddress -InterfaceIndex $n[0].ifIndex -AddressFamily IPv4 -ErrorAction Stop | Where-Object {$_.IPAddress -eq $r.Settings.Gateway -and $_.PrefixLength -eq $r.Settings.PrefixLength})
 if($r.State-ne'Preparing'-and$addresses.Count-ne1){throw 'Owned gateway or prefix changed'}
 return $n[0]
}
function GatewayInterface($switchName,$cfg) {
 $v=@(Get-VMNetworkAdapter -ManagementOS -SwitchName $switchName -ErrorAction Stop)
 $candidates=@()
 foreach($nic in @(Get-NetAdapter -IncludeHidden)){
  $mac=$nic.MacAddress.Replace('-','');$matches=@($v|Where-Object {$_.MacAddress.Replace('-','')-eq$mac})
  if(-not$matches.Count){continue}
  $addresses=@(Get-NetIPAddress -InterfaceIndex $nic.ifIndex -AddressFamily IPv4 -ErrorAction Stop|Where-Object {$_.IPAddress-eq$cfg.Gateway-and$_.PrefixLength-eq$cfg.PrefixLength})
  if($addresses.Count){
   if($addresses.Count-ne1-or$matches.Count-ne1){throw 'Configured gateway management interface is ambiguous'}
   $candidates+=$nic
  }
 }
 if($candidates.Count-ne1){throw 'Existing switch must have exactly one management interface with the configured gateway and prefix'}
 return $candidates[0]
}
function Enabled($cfg,$key) { if($cfg.PSObject.Properties[$key]){return [bool]$cfg.$key};return $true }
function NormalizeSettings($cfg) {
 foreach($key in @('EnableNat','EnableDhcp')) { if(-not$cfg.PSObject.Properties[$key]){$cfg|Add-Member -NotePropertyName $key -NotePropertyValue $true} }
 return $cfg
}
function Owns($r,$key) { if($r.PSObject.Properties[$key]){return [bool]$r.$key};return $true }
function IPNumber([string]$text){$b=[Net.IPAddress]::Parse($text).GetAddressBytes();if($b.Length-ne4){throw 'IPv4 required'};return ([uint64]$b[0]*16777216+[uint64]$b[1]*65536+[uint64]$b[2]*256+$b[3])}
function ExistingNat($cfg) {
 if(-not$cfg.ExistingNatName){throw 'Select an existing NAT explicitly'}
 if(@($cfg.Mappings|Where-Object {$null-ne$_}).Count){throw 'Mappings on an existing shared NAT are read-only'}
 $nat=Get-NetNat -Name $cfg.ExistingNatName -ErrorAction Stop
 $parts=$nat.InternalIPInterfaceAddressPrefix.ToString().Split('/');$start=IPNumber $parts[0];$end=$start+[math]::Pow(2,32-[int]$parts[1])-1
 $first=IPNumber $cfg.Network;$last=$first+[math]::Pow(2,32-[int]$cfg.PrefixLength)-1
 if($first-lt$start-or$last-gt$end){throw 'Selected NAT prefix does not cover this scope'}
 return $nat
}
function OwnedNat($r, $verifiedMappings=$null) {
 if($null-ne$verifiedMappings){$verifiedMappings.Value=@()}
 if(-not(Owns $r 'OwnsNat')){
  if(-not(Enabled $r.Settings 'EnableNat')){return $null}
  $n=ExistingNat $r.Settings
  if($n.Name-ne$r.NatName-or$n.InternalIPInterfaceAddressPrefix.ToString()-ne$r.NatCidr){throw 'Associated NAT identity or prefix changed'}
  return $n
 }
 $n=Get-NetNat -Name $r.NatName -ErrorAction SilentlyContinue
 if($n-and(-not(Enabled $r.Settings 'EnableNat'))){throw 'An unexpected NAT uses the disabled scope identity'}
 if($n-and($n.InternalIPInterfaceAddressPrefix.ToString()-ne$r.Cidr)){throw 'Owned NAT configuration changed'}
 if($n){
  $actual=@(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop);$expected=@($r.Settings.Mappings | Where-Object {$null-ne$_})
  $transitional=$r.State-in@('Preparing','Updating','RecoveryRequired')
  if(($actual.Count-ne$expected.Count-or$actual.Count-ne@($r.MappingIds).Count)-and-not($transitional-and$actual.Count-le$expected.Count-and$actual.Count-le@($r.MappingIds).Count)){throw 'Owned NAT mapping count changed'}
  foreach($item in $actual){
)PS"
LR"PS(   if(@($r.MappingIds)-notcontains [string]$item.StaticMappingID){throw 'NAT contains an unowned mapping'}
   $protocol=[string]$item.Protocol;if($protocol-eq'6'){$protocol='TCP'}elseif($protocol-eq'17'){$protocol='UDP'}
   $match=@($expected|Where-Object {$_.Protocol-eq$protocol-and[int]$_.ExternalPort-eq[int]$item.ExternalPort-and[int]$_.InternalPort-eq[int]$item.InternalPort-and$_.InternalAddress-eq$item.InternalIPAddress})
   if($match.Count-ne1-or([string]$item.ExternalIPAddress -notin @('0.0.0.0/0','0.0.0.0'))){throw 'Owned NAT mapping values changed'}
  }
  # Expose only the same snapshot that passed all ownership/value checks.
  if($null-ne$verifiedMappings){$verifiedMappings.Value=$actual}
 }
 return $n
}
function AssertNatUnshared($r) {
 if(Test-Path $root){foreach($key in Get-ChildItem $root){$other=ReadRecord $key.PSChildName;if($other.Id-ne$r.Id-and(Enabled $other.Settings 'EnableNat')-and$other.NatName-eq$r.NatName){throw 'Another managed scope uses this NAT. Detach that scope before changing or deleting the owned NAT.'}}}
}
)PS"
LR"PS(function FirewallFields($r) {
 $defaults=@{FirewallRuleName=('NanaBox.Dhcp.'+$r.Id);FirewallRuleCreated=$false;FirewallInterfaceAlias='';FirewallEnabled=$false}
 foreach($key in $defaults.Keys){if(-not$r.PSObject.Properties[$key]){$r|Add-Member -NotePropertyName $key -NotePropertyValue $defaults[$key]}}
 if($r.FirewallRuleName-ne('NanaBox.Dhcp.'+$r.Id)){throw 'Firewall ownership journal mismatch'}
}
function OwnedFirewall($r,$store='PersistentStore') {
 FirewallFields $r
 $rules=@(Get-NetFirewallRule -PolicyStore $store -Name $r.FirewallRuleName -ErrorAction SilentlyContinue)
 if(-not$r.FirewallRuleCreated){if($rules.Count){throw 'Firewall name is already used by an unowned rule'};return $null}
 if($rules.Count-ne1){throw 'Owned DHCP firewall rule is missing or ambiguous'}
 $rule=$rules[0]
 $port=@($rule|Get-NetFirewallPortFilter -ErrorAction Stop);$iface=@($rule|Get-NetFirewallInterfaceFilter -ErrorAction Stop)
 $service=@($rule|Get-NetFirewallServiceFilter -ErrorAction Stop);$address=@($rule|Get-NetFirewallAddressFilter -ErrorAction Stop)
 $app=@($rule|Get-NetFirewallApplicationFilter -ErrorAction Stop)
 if($rule.Direction-ne'Inbound'-or$rule.Action-ne'Allow'-or[string]$rule.Profile-ne'Any'-or([string]$rule.Enabled-ne([string]$r.FirewallEnabled))){throw 'Owned DHCP firewall rule policy changed'}
 if($port.Count-ne1-or[string]$port[0].Protocol-notin@('UDP','17')-or@($port[0].LocalPort).Count-ne1-or[string]$port[0].LocalPort-ne'67'-or@($port[0].RemotePort).Count-ne1-or[string]$port[0].RemotePort-ne'68'){throw 'Owned DHCP firewall port filter changed'}
 if($iface.Count-ne1-or@($iface[0].InterfaceAlias).Count-ne1-or[string]$iface[0].InterfaceAlias-ne$r.FirewallInterfaceAlias){throw 'Owned DHCP firewall interface filter changed'}
 if($service.Count-ne1-or$service[0].Service-ne'NanaBox.Runtime'-or$app.Count-ne1-or$app[0].Program-ne'Any'){throw 'Owned DHCP firewall service filter changed'}
 if($address.Count-ne1-or[string]$address[0].LocalAddress-ne'Any'-or[string]$address[0].RemoteAddress-ne'Any'){throw 'Owned DHCP firewall address filter changed'}
 return $rule
}
function SetOwnedFirewall($r,$enabled) {
 $nic=OwnedSwitch $r
 if($nic.Name.IndexOfAny([char[]]'*?[]')-ge0){throw 'DHCP firewall requires a host interface alias without wildcard characters'}
 $rule=OwnedFirewall $r
 $value=if($enabled){'True'}else{'False'}
 if($rule){
  $null=Set-NetFirewallRule -PolicyStore PersistentStore -Name $r.FirewallRuleName -Enabled $value -InterfaceAlias $nic.Name -ErrorAction Stop
 } else {
  # Service-scoped, interface-scoped DHCP only. Any addresses are required for
  # initial 0.0.0.0:68 -> 255.255.255.255:67 discovery on Public profiles.
  $null=Get-Service -Name 'NanaBox.Runtime' -ErrorAction Stop
  $null=New-NetFirewallRule -PolicyStore PersistentStore -Name $r.FirewallRuleName -DisplayName ('NanaBox DHCP '+$r.Id) -Direction Inbound -Action Allow -Enabled $value -Profile Any -Protocol UDP -LocalPort 67 -RemotePort 68 -LocalAddress Any -RemoteAddress Any -Service 'NanaBox.Runtime' -Program Any -InterfaceAlias $nic.Name -EdgeTraversalPolicy Block -ErrorAction Stop
  $r.FirewallRuleCreated=$true
 }
 $r.FirewallInterfaceAlias=$nic.Name;$r.FirewallEnabled=[bool]$enabled
 $null=OwnedFirewall $r
}
function RemoveOwnedFirewall($r) {
 $rule=OwnedFirewall $r
 if($rule){Remove-NetFirewallRule -PolicyStore PersistentStore -Name $r.FirewallRuleName -ErrorAction Stop;$r.FirewallRuleCreated=$false}
}
function CommitRecord($r) {
 FirewallFields $r
 $oldCreated=[bool]$r.FirewallRuleCreated;$oldEnabled=[bool]$r.FirewallEnabled;$oldAlias=$r.FirewallInterfaceAlias
 try {SetOwnedFirewall $r ([bool]$r.DhcpApproved);if($r.DhcpApproved){$null=OwnedFirewall $r 'ActiveStore'};SaveRecord $r}
 catch {
  $original=$_
  try {
   if($oldCreated){
    $null=OwnedFirewall $r
    $oldValue=if($oldEnabled){'True'}else{'False'}
    $null=Set-NetFirewallRule -PolicyStore PersistentStore -Name $r.FirewallRuleName -Enabled $oldValue -InterfaceAlias $oldAlias -ErrorAction Stop
    $r.FirewallInterfaceAlias=$oldAlias;$r.FirewallEnabled=$oldEnabled;$null=OwnedFirewall $r
   }else{RemoveOwnedFirewall $r;$r.FirewallInterfaceAlias=$oldAlias;$r.FirewallEnabled=$oldEnabled}
  } catch {$r.DhcpApproved=$false;$r.State='RecoveryRequired';SaveRecord $r;throw ('DHCP firewall rollback failed; recovery required: '+$_.Exception.Message)}
  throw $original
 }
}
)PS"
LR"PS(function RemoveOwned($r) {
 $nic=OwnedSwitch $r
 $nat=OwnedNat $r
 $null=OwnedFirewall $r
 if($nat-and(Owns $r 'OwnsNat')){
  AssertNatUnshared $r
  $m=@(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop)
  foreach($item in $m){if(@($r.MappingIds)-notcontains [string]$item.StaticMappingID){throw 'NAT contains unowned mappings; recovery requires review'}}
  foreach($item in $m){Remove-NetNatStaticMapping -StaticMappingID $item.StaticMappingID -Confirm:$false -ErrorAction Stop}
  Remove-NetNat -Name $r.NatName -Confirm:$false -ErrorAction Stop
 }
 RemoveOwnedFirewall $r;SaveRecord $r
 # Removing a dedicated switch removes only its own host vNIC. Never change an
 # existing interface, global forwarding, DNS, ICS, or Default Switch settings.
 if(Owns $r 'OwnsSwitch'){Remove-VMSwitch -Id ([guid]$r.SwitchId) -Force -ErrorAction Stop}
 Remove-Item -LiteralPath (Join-Path $root $r.Id) -Force
}
switch($a.Action){
'HostNatDhcpCapabilities' {
 # Include journal and rollback dependencies, not just the creation cmdlets.
 $read=@('Get-Item','Get-Acl','Split-Path','Join-Path','Test-Path','Get-ItemProperty','ConvertFrom-Json','ConvertTo-Json','Add-Member')
 $list=$read+@('Get-ChildItem')
 $write=$read+@('New-Object','Set-Acl','New-Item','Set-ItemProperty','ConvertTo-Json')
 $firewallRead=@('Get-NetFirewallRule','Get-NetFirewallPortFilter','Get-NetFirewallInterfaceFilter','Get-NetFirewallServiceFilter','Get-NetFirewallAddressFilter','Get-NetFirewallApplicationFilter')
 $firewallWrite=$firewallRead+@('Get-Service','New-NetFirewallRule','Set-NetFirewallRule','Remove-NetFirewallRule')
 $inspect=$read+$firewallRead+@('Get-ChildItem','Get-VMSwitch','Get-VMNetworkAdapter','Get-NetAdapter','Get-NetIPAddress','Get-NetNat','Get-NetNatStaticMapping','Where-Object')
 $remove=$inspect+$firewallWrite+@('Remove-NetNatStaticMapping','Remove-NetNat','Remove-VMSwitch','Remove-Item')
 $dependencies=@{
  HostNatDhcpCandidates=$read+@('Get-VMSwitch','Get-NetNat','Where-Object','Select-Object','ForEach-Object')
  HostNatDhcpList=$list
  HostNatDhcpInspect=$inspect
  HostNatDhcpCreate=$write+$remove+@('Get-NetRoute','New-VMSwitch','New-NetIPAddress','New-NetNat','Add-NetNatStaticMapping')
  HostNatDhcpUpdate=$write+$inspect+$firewallWrite+@('New-NetNat','Add-NetNatStaticMapping','Remove-NetNatStaticMapping','Remove-NetNat')
  HostNatDhcpAuthorize=$write+$inspect+$firewallWrite+@('Get-ChildItem')
  HostNatDhcpRevoke=$write+$inspect+$firewallWrite
  HostNatDhcpDelete=$remove
 }
 $actions=@{};$allMissing=@()
 foreach($action in $dependencies.Keys){$missing=@($dependencies[$action]|Where-Object {-not(Get-Command $_ -ErrorAction SilentlyContinue)}|Select-Object -Unique);$actions[$action]=@{Available=($missing.Count-eq0);Missing=$missing};$allMissing+=$missing}
 $missing=@($allMissing|Select-Object -Unique)
 @{Available=($missing.Count-eq0);Missing=$missing;Actions=$actions;DhcpBackend='NanaBox user-mode DHCP';RequiresElevation=$true}|ConvertTo-Json -Depth 10 -Compress;break
}
'HostNatDhcpCandidates' {
 $switches=@(Get-VMSwitch -ErrorAction Stop|Where-Object {$_.SwitchType-eq'Internal'-and$_.Name-ne'Default Switch'}|ForEach-Object {@{Id=$_.Id.ToString('D');Name=$_.Name}})
 $nats=@(Get-NetNat -ErrorAction Stop|ForEach-Object {@{Name=$_.Name;InternalIPInterfaceAddressPrefix=$_.InternalIPInterfaceAddressPrefix.ToString()}})
 @{Switches=$switches;Nats=$nats}|ConvertTo-Json -Depth 10 -Compress;break
}
'HostNatDhcpList' {
 $items=@();if(Test-Path $root){foreach($key in Get-ChildItem $root){$r=ReadRecord $key.PSChildName;$items+= $r}}
 @{Items=$items}|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpInspect' {
 $r=ReadRecord $a.Id
 if($a.PSObject.Properties['ExpectedRevision']-and$r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 $nic=OwnedSwitch $r;$mappings=@();$nat=OwnedNat $r ([ref]$mappings);$firewall=OwnedFirewall $r;$effective=$null;if($firewall){$effective=OwnedFirewall $r 'ActiveStore'}
 @{Record=$r;InterfaceIndex=$nic.ifIndex;NatPresent=($null-ne$nat);Mappings=$mappings;Firewall=@{Present=($null-ne$firewall);EffectivePresent=($null-ne$effective);EnforcementStatus=([string]$effective.EnforcementStatus);PrimaryStatus=([string]$effective.PrimaryStatus);PolicyStore='ActiveStore';Name=$r.FirewallRuleName;Enabled=$r.FirewallEnabled;InterfaceAlias=$r.FirewallInterfaceAlias;Service='NanaBox.Runtime';Protocol='UDP';LocalPort=67;RemotePort=68;Profiles='Any'}}|ConvertTo-Json -Depth 20 -Compress;break
}
)PS"
LR"PS('HostNatDhcpCreate' {
 # WinNAT supports one internal NAT prefix. DHCP-only scopes remain independent.
 # Never claim an existing NAT with a matching name or subnet.
 if((Enabled $a.Settings 'EnableNat')-and-not$a.Settings.ExistingNatName-and@(Get-NetNat -ErrorAction Stop).Count){throw 'Windows WinNAT supports one internal prefix. An existing NAT prevents enabling NAT for this new scope; disable NAT to create an independent DHCP scope.'}
 $cfg=NormalizeSettings $a.Settings; $cidr=([string]$cfg.Network)+'/'+([string]$cfg.PrefixLength)
 if(-not$a.PSObject.Properties['SwitchId']){
 $first=IPNumber $cfg.Network;$last=$first+[math]::Pow(2,32-[int]$cfg.PrefixLength)-1
 foreach($ip in Get-NetIPAddress -AddressFamily IPv4 -ErrorAction Stop){$n=IPNumber $ip.IPAddress;$span=[math]::Pow(2,32-$ip.PrefixLength);$start=[math]::Floor($n/$span)*$span;if($first-le($start+$span-1)-and$last-ge$start){throw 'Requested subnet overlaps an existing host interface'}}
 foreach($route in Get-NetRoute -AddressFamily IPv4 -ErrorAction Stop){if($route.DestinationPrefix-eq'0.0.0.0/0'){continue};$parts=$route.DestinationPrefix.Split('/');$start=IPNumber $parts[0];$end=$start+[math]::Pow(2,32-[int]$parts[1])-1;if($first-le$end-and$last-ge$start){throw 'Requested subnet overlaps an existing host route'}}
 }
 $id=[guid]::NewGuid().ToString('D');$name='NanaBox.Internal.'+$id
 $selected=$null
 if($a.PSObject.Properties['SwitchId']){
  $selected=Get-VMSwitch -Id ([guid]$a.SwitchId) -ErrorAction Stop
  if($selected.SwitchType-ne'Internal'-or$selected.Name-eq'Default Switch'){throw 'Select an ordinary Internal switch'}
  $name=$selected.Name
  $hostNic=GatewayInterface $name $cfg
  if(Test-Path $root){foreach($key in Get-ChildItem $root){$other=ReadRecord $key.PSChildName;if($other.SwitchId-eq$selected.Id.ToString('D')){throw 'This switch already has a managed scope; edit that scope instead'}}}
 } else {if($a.PSObject.Properties['Name']){$name=[string]$a.Name};if(Get-VMSwitch -Name $name -ErrorAction SilentlyContinue){throw 'A switch with this name already exists'}}
 $associated=$null;if($cfg.EnableNat-and$cfg.ExistingNatName){$associated=ExistingNat $cfg}
 $r=[pscustomobject]@{Id=$id;OwnsSwitch=($null-eq$selected);OwnsNat=($null-eq$associated);NatCidr='';SwitchId='';SwitchName=$name;InterfaceGuid='';NatName=('NanaBox.Nat.'+$id);Cidr=$cidr;Settings=$cfg;MappingIds=@();State='Preparing';DhcpApproved=$false;Revision=[guid]::NewGuid().ToString('D')}
 if($associated){$r.NatName=$associated.Name;$r.NatCidr=$associated.InternalIPInterfaceAddressPrefix.ToString()}
 SaveRecord $r
 try {
)PS"
LR"PS(  $s=$selected;if(-not$s){$s=New-VMSwitch -Name $name -SwitchType Internal -ErrorAction Stop};$r.SwitchId=$s.Id.ToString('D');SaveRecord $r
  if($selected){
   $resolved=GatewayInterface $s.Name $cfg
   if($resolved.InterfaceGuid.ToString('D')-ne$hostNic.InterfaceGuid.ToString('D')){throw 'Configured gateway interface changed during scope creation'}
   $n=@($resolved)
  } else {
   $v=@(Get-VMNetworkAdapter -ManagementOS -SwitchName $s.Name -ErrorAction Stop);if($v.Count-ne1){throw 'Unable to resolve newly created host vNIC'}
   $mac=$v[0].MacAddress.Replace('-','');$n=@(Get-NetAdapter -IncludeHidden|Where-Object {$_.MacAddress.Replace('-','')-eq$mac});if($n.Count-ne1){throw 'New host vNIC MAC is ambiguous'}
  }
  $r.InterfaceGuid=$n[0].InterfaceGuid.ToString('D');SaveRecord $r
  $null=OwnedSwitch $r
  if($r.OwnsSwitch){
  if(@(Get-NetIPAddress -InterfaceIndex $n[0].ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue | Where-Object {$_.IPAddress-notlike'169.254.*'}).Count){throw 'New host vNIC unexpectedly has a configured address'}
  $null=New-NetIPAddress -InterfaceIndex $n[0].ifIndex -IPAddress $cfg.Gateway -PrefixLength $cfg.PrefixLength -AddressFamily IPv4 -ErrorAction Stop
  } else {
   $addresses=@(Get-NetIPAddress -InterfaceIndex $n[0].ifIndex -AddressFamily IPv4 -ErrorAction Stop|Where-Object {$_.IPAddress-eq$cfg.Gateway-and$_.PrefixLength-eq$cfg.PrefixLength})
   if($addresses.Count-ne1){throw 'Existing switch must already have exactly the configured gateway and prefix. Configure its host address explicitly before adding a scope.'}
  }
  if($cfg.EnableNat-and$r.OwnsNat){$null=New-NetNat -Name $r.NatName -InternalIPInterfaceAddressPrefix $cidr -ErrorAction Stop
  foreach($m in @($cfg.Mappings | Where-Object {$null-ne$_})){$map=Add-NetNatStaticMapping -NatName $r.NatName -Protocol $m.Protocol -ExternalIPAddress '0.0.0.0/0' -ExternalPort $m.ExternalPort -InternalIPAddress $m.InternalAddress -InternalPort $m.InternalPort -ErrorAction Stop;$r.MappingIds+= [string]$map.StaticMappingID;SaveRecord $r}
  }
  $r.DhcpApproved=[bool]$cfg.EnableDhcp;$r.State=if($r.DhcpApproved){'DhcpStarting'}else{'DhcpStopped'};CommitRecord $r;$r|ConvertTo-Json -Depth 20 -Compress
 } catch {
  $original=$_;$r.State='RecoveryRequired';SaveRecord $r
  if($r.SwitchId-and$r.InterfaceGuid){try{RemoveOwned $r}catch{}}
  throw $original
 };break
}

)PS"
LR"PS('HostNatDhcpUpdate' {
 $r=ReadRecord $a.Id;if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 if($r.State-eq'RecoveryRequired'){throw 'Resolve the recorded recovery state before editing this scope'}
 $null=OwnedSwitch $r;$oldNat=OwnedNat $r
 if((Enabled $r.Settings 'EnableNat')-and-not$oldNat){throw 'Owned NAT is missing; recover the scope before editing'}
 $cfg=NormalizeSettings $a.Settings
 foreach($key in @('Network','PrefixLength','Gateway')){if($cfg.$key-ne$r.Settings.$key){throw 'Network, prefix and gateway are fixed for this switch. Create a new scope to change them.'}}
 $wasApproved=[bool]$r.DhcpApproved
 $nextState=if($cfg.EnableDhcp){'DhcpStarting'}elseif($wasApproved-or$r.State-ne'DhcpStopped'){'DhcpStopping'}else{'DhcpStopped'}
 if((-not(Owns $r 'OwnsNat'))-or$cfg.ExistingNatName){
  if((Owns $r 'OwnsNat')-and$oldNat){throw 'Disable the owned NAT before associating an existing shared NAT'}
  $associated=$null;if($cfg.EnableNat){$associated=ExistingNat $cfg}
  $beforeAssociation=$r|ConvertTo-Json -Depth 20 -Compress
  $r.OwnsNat=$false;$r.MappingIds=@()
  if($associated){$r.NatName=$associated.Name;$r.NatCidr=$associated.InternalIPInterfaceAddressPrefix.ToString()}
  $r.Settings=$cfg;$r.DhcpApproved=[bool]$cfg.EnableDhcp;$r.Revision=[guid]::NewGuid().ToString('D');$r.State=$nextState
  try{CommitRecord $r}catch{if($r.State-eq'RecoveryRequired'){throw};$original=$_;$r=$beforeAssociation|ConvertFrom-Json;SaveRecord $r;throw $original}
  $r|ConvertTo-Json -Depth 20 -Compress;break
 }
 if($cfg.EnableNat){foreach($nat in @(Get-NetNat -ErrorAction Stop)){if($nat.Name-ne$r.NatName){throw 'Windows WinNAT supports one internal prefix. Another NAT prevents enabling NAT on this scope; disable NAT to use DHCP only.'}}}
 # The host mutation mutex serializes journal changes; the responder rechecks
 # revisions. DhcpStopping is acknowledged by the worker after dropping leases.
 # Persist created mapping IDs so recovery only removes verified owned mappings.
 $before=$r|ConvertTo-Json -Depth 20 -Compress
 $natChanged=(Enabled $r.Settings 'EnableNat')-ne[bool]$cfg.EnableNat
 if($cfg.EnableNat-and(($r.Settings.Mappings|ConvertTo-Json -Depth 10 -Compress)-ne($cfg.Mappings|ConvertTo-Json -Depth 10 -Compress))){$natChanged=$true}
 if(-not$natChanged){
  $r.Settings=$cfg;$r.DhcpApproved=[bool]$cfg.EnableDhcp;$r.Revision=[guid]::NewGuid().ToString('D');$r.State=$nextState
  try{CommitRecord $r}catch{if($r.State-eq'RecoveryRequired'){throw};$original=$_;$r=$before|ConvertFrom-Json;SaveRecord $r;throw $original}
  $r|ConvertTo-Json -Depth 20 -Compress;break
 }
 if($oldNat){AssertNatUnshared $r}
 try {
  $r.State='Updating';$r.DhcpApproved=$false;SaveRecord $r
  if($oldNat){
   foreach($map in @(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop)){Remove-NetNatStaticMapping -StaticMappingID $map.StaticMappingID -Confirm:$false -ErrorAction Stop}
   Remove-NetNat -Name $r.NatName -Confirm:$false -ErrorAction Stop
  }
  $r.Settings=$cfg;$r.MappingIds=@();$r.DhcpApproved=$false;$r.State='Updating';SaveRecord $r
  if($cfg.EnableNat){
   $null=New-NetNat -Name $r.NatName -InternalIPInterfaceAddressPrefix $r.Cidr -ErrorAction Stop
   foreach($m in @($cfg.Mappings|Where-Object {$null-ne$_})){$map=Add-NetNatStaticMapping -NatName $r.NatName -Protocol $m.Protocol -ExternalIPAddress '0.0.0.0/0' -ExternalPort $m.ExternalPort -InternalIPAddress $m.InternalAddress -InternalPort $m.InternalPort -ErrorAction Stop;$r.MappingIds+=[string]$map.StaticMappingID;SaveRecord $r}
  }
  $r.DhcpApproved=[bool]$cfg.EnableDhcp;$r.Revision=[guid]::NewGuid().ToString('D');$r.State=$nextState;CommitRecord $r
  $r|ConvertTo-Json -Depth 20 -Compress
 } catch {
  $original=$_
  try {
   # Verify the complete current resource snapshot before rollback removal.
   $current=OwnedNat $r
   if($current){foreach($map in @(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop)){Remove-NetNatStaticMapping -StaticMappingID $map.StaticMappingID -Confirm:$false -ErrorAction Stop};Remove-NetNat -Name $r.NatName -Confirm:$false -ErrorAction Stop}
   $r=$before|ConvertFrom-Json;$restoredState=$r.State;$restoredApproval=$r.DhcpApproved;$r.State='Updating';$r.DhcpApproved=$false;$r.MappingIds=@();SaveRecord $r
   if(Enabled $r.Settings 'EnableNat'){
    $null=New-NetNat -Name $r.NatName -InternalIPInterfaceAddressPrefix $r.Cidr -ErrorAction Stop
    foreach($m in @($r.Settings.Mappings|Where-Object {$null-ne$_})){$map=Add-NetNatStaticMapping -NatName $r.NatName -Protocol $m.Protocol -ExternalIPAddress '0.0.0.0/0' -ExternalPort $m.ExternalPort -InternalIPAddress $m.InternalAddress -InternalPort $m.InternalPort -ErrorAction Stop;$r.MappingIds+=[string]$map.StaticMappingID;SaveRecord $r}
   }
   $r.State=$restoredState;$r.DhcpApproved=$restoredApproval;CommitRecord $r
  } catch {$r.DhcpApproved=$false;$r.State='RecoveryRequired';$r.Revision=[guid]::NewGuid().ToString('D');SaveRecord $r;throw ('Scope update and rollback failed; recovery is required: '+$_.Exception.Message)}
  throw $original
 };break
}
)PS"
LR"PS('HostNatDhcpAuthorize' {
 $r=ReadRecord $a.Id;if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 $null=OwnedSwitch $r;if((Enabled $r.Settings 'EnableNat')-and-not(OwnedNat $r)){throw 'Owned NAT is missing'}
 if(-not(Enabled $r.Settings 'EnableDhcp')){throw 'Enable DHCP in scope settings first'}
 $r.DhcpApproved=$true;$r.Revision=[guid]::NewGuid().ToString('D');$r.State='DhcpStarting';CommitRecord $r;$r|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpRevoke' {
 $r=ReadRecord $a.Id;if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 $r.DhcpApproved=$false;$r.Revision=[guid]::NewGuid().ToString('D');$r.State='DhcpStopping';CommitRecord $r;$r|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpDelete' {
 $r=ReadRecord $a.Id
 if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 # Service must revoke and durably acknowledge DHCP authorization first.
 if($r.DhcpApproved-or$r.State-ne'DhcpStopped'){throw 'Stop and revoke the owned DHCP service before deleting this network'}
 RemoveOwned $r;@{Deleted=$true}|ConvertTo-Json -Compress;break
}
default {throw 'Unknown native NAT management action'}
}
)PS";
}
