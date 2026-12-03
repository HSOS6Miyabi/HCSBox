#pragma once
namespace NanaBox::HostNatDhcp
{
// Appends to the established elevated RunHostScript envelope ($a contains JSON).
// The caller validates Settings::Parse before invoking Create.
inline constexpr wchar_t ManagementScript[] = LR"PS(
$root='HKLM:\SOFTWARE\NanaBox\HostNatDhcp'
function AssertProtectedKey($key) {
 $acl=Get-Acl -LiteralPath $key -ErrorAction Stop
 $trusted=@('S-1-5-18','S-1-5-32-544')
 if($trusted-notcontains $acl.GetOwner([System.Security.Principal.SecurityIdentifier]).Value){throw 'Registry ownership is not trusted'}
 $writes=[System.Security.AccessControl.RegistryRights]::SetValue -bor [System.Security.AccessControl.RegistryRights]::CreateSubKey -bor [System.Security.AccessControl.RegistryRights]::Delete -bor [System.Security.AccessControl.RegistryRights]::ChangePermissions -bor [System.Security.AccessControl.RegistryRights]::TakeOwnership
 foreach($ace in $acl.GetAccessRules($true,$true,[System.Security.Principal.SecurityIdentifier])){if($ace.AccessControlType-eq'Allow'-and($ace.RegistryRights-band$writes)-and$trusted-notcontains $ace.IdentityReference.Value){throw 'Registry journal permits an untrusted writer'}}
}
function ProtectKey($key) {
 $acl=New-Object System.Security.AccessControl.RegistrySecurity
 $acl.SetAccessRuleProtection($true,$false)
 foreach($sidText in @('S-1-5-18','S-1-5-32-544')) { $sid=New-Object System.Security.Principal.SecurityIdentifier($sidText); $rule=New-Object System.Security.AccessControl.RegistryAccessRule($sid,'FullControl','ContainerInherit','None','Allow'); $acl.AddAccessRule($rule) }
 $readers=New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-545'); $readRule=New-Object System.Security.AccessControl.RegistryAccessRule($readers,'ReadKey','ContainerInherit','None','Allow'); $acl.AddAccessRule($readRule)
 $acl.SetOwner((New-Object System.Security.Principal.SecurityIdentifier('S-1-5-32-544'))); Set-Acl -LiteralPath $key -AclObject $acl
}
function SaveRecord($r) { $parent=Split-Path $root; if(Test-Path $parent){AssertProtectedKey $parent}else{$null=New-Item -Path $parent -Force}; ProtectKey $parent; if(Test-Path $root){AssertProtectedKey $root}; $null=New-Item -Path $root -Force; ProtectKey $root; $key=Join-Path $root $r.Id; if(Test-Path $key){AssertProtectedKey $key}; $null=New-Item -Path $key -Force; ProtectKey $key; Set-ItemProperty -LiteralPath $key -Name Record -Value ($r|ConvertTo-Json -Depth 20 -Compress) }
function ReadRecord($id) { $g=[guid]::Parse($id); $key=Join-Path $root $g.ToString('D'); AssertProtectedKey (Split-Path $root); AssertProtectedKey $root; AssertProtectedKey $key; $r=(Get-ItemProperty -LiteralPath $key -Name Record -ErrorAction Stop).Record|ConvertFrom-Json; if($r.Id-ne$g.ToString('D')){throw 'Ownership journal mismatch'}; return $r }
function OwnedSwitch($r) {
 $s=Get-VMSwitch -Id ([guid]$r.SwitchId) -ErrorAction Stop
 if($s.SwitchType-ne'Internal'-or$s.Name-ne$r.SwitchName-or$s.Name-eq'Default Switch'){throw 'Owned Internal switch identity changed'}
 $v=@(Get-VMNetworkAdapter -ManagementOS -SwitchName $s.Name -ErrorAction Stop)
 if($v.Count-ne1){throw 'Expected exactly one owned management adapter'}
 $mac=$v[0].MacAddress.Replace('-',''); $n=@(Get-NetAdapter -IncludeHidden | Where-Object {$_.MacAddress.Replace('-','')-eq$mac})
 if($n.Count-ne1-or$n[0].InterfaceGuid.ToString('D')-ne$r.InterfaceGuid){throw 'Owned host interface identity changed'}
 $addresses=@(Get-NetIPAddress -InterfaceIndex $n[0].ifIndex -AddressFamily IPv4 -ErrorAction Stop | Where-Object {$_.IPAddress -eq $r.Settings.Gateway -and $_.PrefixLength -eq $r.Settings.PrefixLength})
 if($r.State-ne'Preparing'-and$addresses.Count-ne1){throw 'Owned gateway or prefix changed'}
 return $n[0]
}
function OwnedNat($r, $verifiedMappings=$null) {
 if($null-ne$verifiedMappings){$verifiedMappings.Value=@()}
 $n=Get-NetNat -Name $r.NatName -ErrorAction SilentlyContinue
 if($n-and($n.InternalIPInterfaceAddressPrefix.ToString()-ne$r.Cidr)){throw 'Owned NAT configuration changed'}
 if($n){
  $actual=@(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop);$expected=@($r.Settings.Mappings | Where-Object {$null-ne$_})
  if($actual.Count-ne$expected.Count-or$actual.Count-ne@($r.MappingIds).Count){throw 'Owned NAT mapping count changed'}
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
function RemoveOwned($r) {
 $nic=OwnedSwitch $r
 $nat=OwnedNat $r
 if($nat){
  $m=@(Get-NetNatStaticMapping -NatName $r.NatName -ErrorAction Stop)
  foreach($item in $m){if(@($r.MappingIds)-notcontains [string]$item.StaticMappingID){throw 'NAT contains unowned mappings; recovery requires review'}}
  foreach($item in $m){Remove-NetNatStaticMapping -StaticMappingID $item.StaticMappingID -Confirm:$false -ErrorAction Stop}
  Remove-NetNat -Name $r.NatName -Confirm:$false -ErrorAction Stop
 }
 # Removing a dedicated switch removes only its own host vNIC. Never change an
 # existing interface, global forwarding, DNS, ICS, or Default Switch settings.
 Remove-VMSwitch -Id ([guid]$r.SwitchId) -Force -ErrorAction Stop
 Remove-Item -LiteralPath (Join-Path $root $r.Id) -Force
}
switch($a.Action){
'HostNatDhcpCapabilities' {
 # Include journal and rollback dependencies, not just the creation cmdlets.
 $read=@('Get-Acl','Split-Path','Join-Path','Test-Path','Get-ItemProperty','ConvertFrom-Json','ConvertTo-Json')
 $list=$read+@('Get-ChildItem')
 $write=$read+@('New-Object','Set-Acl','New-Item','Set-ItemProperty','ConvertTo-Json')
 $inspect=$read+@('Get-VMSwitch','Get-VMNetworkAdapter','Get-NetAdapter','Get-NetIPAddress','Get-NetNat','Get-NetNatStaticMapping','Where-Object')
 $remove=$inspect+@('Remove-NetNatStaticMapping','Remove-NetNat','Remove-VMSwitch','Remove-Item')
 $dependencies=@{
  HostNatDhcpList=$list
  HostNatDhcpInspect=$inspect
  HostNatDhcpCreate=$write+$remove+@('Get-NetRoute','New-VMSwitch','New-NetIPAddress','New-NetNat','Add-NetNatStaticMapping')
  HostNatDhcpAuthorize=$write+$inspect+@('Get-ChildItem')
  HostNatDhcpRevoke=$write
  HostNatDhcpDelete=$remove
 }
 $actions=@{};$allMissing=@()
 foreach($action in $dependencies.Keys){$missing=@($dependencies[$action]|Where-Object {-not(Get-Command $_ -ErrorAction SilentlyContinue)}|Select-Object -Unique);$actions[$action]=@{Available=($missing.Count-eq0);Missing=$missing};$allMissing+=$missing}
 $missing=@($allMissing|Select-Object -Unique)
 @{Available=($missing.Count-eq0);Missing=$missing;Actions=$actions;DhcpBackend='NanaBox user-mode DHCP';RequiresElevation=$true}|ConvertTo-Json -Depth 10 -Compress;break
}
'HostNatDhcpList' {
 $items=@();if(Test-Path $root){foreach($key in Get-ChildItem $root){$r=ReadRecord $key.PSChildName;$items+= $r}}
 @{Items=$items}|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpInspect' {
 $r=ReadRecord $a.Id
 if($a.PSObject.Properties['ExpectedRevision']-and$r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 $nic=OwnedSwitch $r;$mappings=@();$nat=OwnedNat $r ([ref]$mappings)
 @{Record=$r;InterfaceIndex=$nic.ifIndex;NatPresent=($null-ne$nat);Mappings=$mappings}|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpCreate' {
 # WinNAT supports only one internal NAT subnet. Refuse all existing NATs
 # rather than claiming a foreign object with a matching name or subnet.
 if(@(Get-NetNat -ErrorAction Stop).Count){throw 'An existing WinNAT instance prevents creating an isolated managed NAT'}
 $cfg=$a.Settings; $cidr=([string]$cfg.Network)+'/'+([string]$cfg.PrefixLength)
 function IPNumber([string]$text){$b=[Net.IPAddress]::Parse($text).GetAddressBytes();if($b.Length-ne4){throw 'IPv4 required'};return ([uint64]$b[0]*16777216+[uint64]$b[1]*65536+[uint64]$b[2]*256+$b[3])}
 $first=IPNumber $cfg.Network;$last=$first+[math]::Pow(2,32-[int]$cfg.PrefixLength)-1
 foreach($ip in Get-NetIPAddress -AddressFamily IPv4 -ErrorAction Stop){$n=IPNumber $ip.IPAddress;$span=[math]::Pow(2,32-$ip.PrefixLength);$start=[math]::Floor($n/$span)*$span;if($first-le($start+$span-1)-and$last-ge$start){throw 'Requested subnet overlaps an existing host interface'}}
 foreach($route in Get-NetRoute -AddressFamily IPv4 -ErrorAction Stop){if($route.DestinationPrefix-eq'0.0.0.0/0'){continue};$parts=$route.DestinationPrefix.Split('/');$start=IPNumber $parts[0];$end=$start+[math]::Pow(2,32-[int]$parts[1])-1;if($first-le$end-and$last-ge$start){throw 'Requested subnet overlaps an existing host route'}}
 $id=[guid]::NewGuid().ToString('D');$name='NanaBox.Internal.'+$id
 $r=[pscustomobject]@{Id=$id;SwitchId='';SwitchName=$name;InterfaceGuid='';NatName=('NanaBox.Nat.'+$id);Cidr=$cidr;Settings=$cfg;MappingIds=@();State='Preparing';DhcpApproved=$false;Revision=[guid]::NewGuid().ToString('D')}
 SaveRecord $r
 try {
)PS"
LR"PS(  $s=New-VMSwitch -Name $name -SwitchType Internal -ErrorAction Stop;$r.SwitchId=$s.Id.ToString('D');SaveRecord $r
  $v=@(Get-VMNetworkAdapter -ManagementOS -SwitchName $name -ErrorAction Stop);if($v.Count-ne1){throw 'Unable to resolve owned host vNIC'}
  $mac=$v[0].MacAddress.Replace('-','');$n=@(Get-NetAdapter -IncludeHidden | Where-Object {$_.MacAddress.Replace('-','')-eq$mac});if($n.Count-ne1){throw 'Host vNIC MAC is ambiguous'}
  $r.InterfaceGuid=$n[0].InterfaceGuid.ToString('D');SaveRecord $r
  $null=OwnedSwitch $r
  if(@(Get-NetIPAddress -InterfaceIndex $n[0].ifIndex -AddressFamily IPv4 -ErrorAction SilentlyContinue | Where-Object {$_.IPAddress-notlike'169.254.*'}).Count){throw 'New host vNIC unexpectedly has a configured address'}
  $null=New-NetIPAddress -InterfaceIndex $n[0].ifIndex -IPAddress $cfg.Gateway -PrefixLength $cfg.PrefixLength -AddressFamily IPv4 -ErrorAction Stop
  $null=New-NetNat -Name $r.NatName -InternalIPInterfaceAddressPrefix $cidr -ErrorAction Stop
  foreach($m in @($cfg.Mappings | Where-Object {$null-ne$_})){$map=Add-NetNatStaticMapping -NatName $r.NatName -Protocol $m.Protocol -ExternalIPAddress '0.0.0.0/0' -ExternalPort $m.ExternalPort -InternalIPAddress $m.InternalAddress -InternalPort $m.InternalPort -ErrorAction Stop;$r.MappingIds+= [string]$map.StaticMappingID;SaveRecord $r}
  $r.State='AwaitingDhcpAuthorization';SaveRecord $r;$r|ConvertTo-Json -Depth 20 -Compress
 } catch {
  $original=$_;$r.State='RecoveryRequired';SaveRecord $r
  if($r.SwitchId-and$r.InterfaceGuid){try{RemoveOwned $r}catch{}}
  throw $original
 };break
}
'HostNatDhcpAuthorize' {
 $r=ReadRecord $a.Id;if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 foreach($key in Get-ChildItem $root){$other=ReadRecord $key.PSChildName;if($other.Id-ne$r.Id-and$other.DhcpApproved){throw 'Another managed DHCP scope is authorized'}}
 $null=OwnedSwitch $r;if(-not(OwnedNat $r)){throw 'Owned NAT is missing'}
 if($r.State -notin @('AwaitingDhcpAuthorization','DhcpStopped','DhcpFaulted')){throw 'Network is not ready for DHCP authorization'}
 $r.DhcpApproved=$true;$r.Revision=[guid]::NewGuid().ToString('D');$r.State='DhcpStarting';SaveRecord $r;$r|ConvertTo-Json -Depth 20 -Compress;break
}
'HostNatDhcpRevoke' {
 $r=ReadRecord $a.Id;if($r.Revision-ne$a.ExpectedRevision){throw 'Network revision changed'}
 $r.DhcpApproved=$false;$r.Revision=[guid]::NewGuid().ToString('D');$r.State='DhcpStopping';SaveRecord $r;$r|ConvertTo-Json -Depth 20 -Compress;break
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
