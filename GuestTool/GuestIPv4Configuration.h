// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

// Included inside the guest service namespace, after GuestNetwork.h.
Json GuestIPv4Capabilities()
{
#ifdef _WIN32
    return {{"Query",true},{"Static",true},{"Dhcp",true},{"Dns",true},{"Persistent",true}};
#else
    bool available=false;
    for(auto path:{"/usr/sbin/ip","/sbin/ip","/usr/bin/ip","/bin/ip"})
        if(::access(path,X_OK)==0)available=true;
    return {{"Query",true},{"Static",available},{"Dhcp",false},{"Dns",false},{"Persistent",false},
        {"Limitation","Runtime static IPv4 only; a guest network manager or DHCP client may overwrite changes. DHCP and persistent configuration require a supported guest network manager."}};
#endif
}

Json GuestIPv4Adapter(std::string const& mac)
{
    auto inventory=NanaBox::GuestNetworkInventory::Query();
    if(!inventory.value("Available",false)||!inventory.value("Complete",false))
        GuestFail("Cannot resolve adapter from incomplete guest network inventory");
    Json result;
    for(auto const& adapter:inventory.at("Interfaces"))
    {
        auto text=adapter.at("MacAddress").get<std::string>();
        if(text.empty()||Mac(text)!=mac)continue;
        if(!result.is_null())GuestFail("Adapter MAC is ambiguous");
        if(adapter.at("Loopback").get<bool>())GuestFail("Loopback adapter cannot be configured");
        result=adapter;
    }
    if(result.is_null())GuestFail("Guest network adapter MAC was not found");
    return result;
}

Json GuestIPv4Normalize(Json const& settings)
{
    auto mode=settings.at("Mode").get<std::string>();
    if(mode=="Dhcp")
    {
        Fields(settings,{"AdapterMac","Mode"});
        return {{"Mode",mode}};
    }
    if(mode!="Static")GuestFail("IPv4 Mode must be Static or Dhcp");
    Fields(settings,{"AdapterMac","Mode","Address","PrefixLength","Gateway","DnsServers","AllowNonPersistent"});
    auto address=Ip::Parse(settings.at("Address").get<std::string>());
    auto unicast=[](Ip const& ip){return ip.Family==4&&!ip.Zero()&&!ip.Loopback()&&ip.Bytes[0]<224&&ip.Bytes[0]!=0;};
    if(!unicast(address))GuestFail("Invalid static IPv4 unicast address");
    auto prefix=static_cast<unsigned>(Integer(settings.at("PrefixLength"),1,32));
    auto number=[](Ip const& ip){return (std::uint32_t(ip.Bytes[0])<<24)|(std::uint32_t(ip.Bytes[1])<<16)|(std::uint32_t(ip.Bytes[2])<<8)|ip.Bytes[3];};
    auto mask=UINT32_MAX<<(32-prefix), host=number(address)&~mask;
    if(prefix<31&&(host==0||host==~mask))GuestFail("Static address is a subnet or broadcast address");
    auto gatewayText=settings.at("Gateway").get<std::string>();
    if(!gatewayText.empty())
    {
        auto gateway=Ip::Parse(gatewayText);
        auto gatewayHost=number(gateway)&~mask;
        if(!unicast(gateway)||number(gateway)==number(address)||prefix==32||
            (number(gateway)&mask)!=(number(address)&mask)||
            (prefix<31&&(gatewayHost==0||gatewayHost==~mask)))GuestFail("Gateway must be a distinct unicast address in the IPv4 subnet");
        gatewayText=gateway.Text();
    }
    auto const& servers=settings.at("DnsServers");
    if(!servers.is_array()||servers.size()>16)GuestFail("Invalid IPv4 DNS server list");
    Json dns=Json::array();std::set<std::string> unique;
    for(auto const& raw:servers)
    {
        auto ip=Ip::Parse(raw.get<std::string>());
        if(!unicast(ip)||!unique.insert(ip.Text()).second)GuestFail("Invalid or duplicate IPv4 DNS server");
        dns.push_back(ip.Text());
    }
    std::string maskText;
    for(unsigned i=0;i<4;++i){if(i)maskText+='.';maskText+=std::to_string((mask>>(24-i*8))&255);}
    return {{"Mode",mode},{"Address",address.Text()},{"PrefixLength",prefix},{"Mask",maskText},
        {"Gateway",gatewayText},{"DnsServers",dns},{"AllowNonPersistent",settings.at("AllowNonPersistent").get<bool>()}};
}

#ifdef _WIN32
constexpr std::string_view WINDOWS_GUEST_IPV4=R"NANABOX(
[Console]::InputEncoding = New-Object System.Text.UTF8Encoding($false)
$ErrorActionPreference='Stop'
$r=[Console]::In.ReadToEnd() | ConvertFrom-Json
function Resolve-IPv4Adapter {
  $adapters=@(Get-NetAdapter -IncludeHidden | Where-Object { (([string]$_.MacAddress)-replace '[:-]','').ToLowerInvariant() -eq $r.AdapterMac })
  if($adapters.Count -ne 1){throw 'Expected exactly one adapter matching the MAC address'}
  $candidate=$adapters[0]
  if(([guid]$candidate.InterfaceGuid) -ne ([guid]$r.AdapterName)){throw 'Adapter identity changed; query again'}
  return $candidate
}
function Read-IPv4Items([string]$Command,[hashtable]$Arguments) {
  try {
    & $Command @Arguments -ErrorAction Stop
  } catch {
    # NetTCPIP filters report no matching rows as a CIM query not-found.
    # Other query failures must not be mistaken for an empty configuration.
    if($_.FullyQualifiedErrorId -notlike 'CmdletizationQuery_NotFound*' -or
       $_.CategoryInfo.Category -ne [Management.Automation.ErrorCategory]::ObjectNotFound){throw}
  }
}
function Canonical-IPv4([string]$Text) {
  $ip=$null
  if($Text -notmatch '^(?:[0-9]{1,3}\.){3}[0-9]{1,3}$' -or
     ![Net.IPAddress]::TryParse($Text,[ref]$ip) -or $ip.ToString() -cne $Text -or
     $Text -eq '0.0.0.0' -or $ip.GetAddressBytes()[0] -ge 224 -or
     $ip.GetAddressBytes()[0] -eq 0 -or $ip.GetAddressBytes()[0] -eq 127) {
    throw 'Cannot safely represent existing IPv4 configuration'
  }
  return $Text
}
function Read-IPv4Profile {
  $adapter=Resolve-IPv4Adapter
  $index=[uint32]$adapter.ifIndex
  if(!$index){throw 'Selected adapter has no interface index'}
  $mode=@()
  foreach($store in @('PersistentStore','ActiveStore')){
    $interface=@(Get-NetIPInterface -InterfaceIndex $index -AddressFamily IPv4 -PolicyStore $store -ErrorAction Stop)
    if($interface.Count -ne 1 -or [string]$interface[0].Dhcp -cnotin @('Enabled','Disabled')){throw 'DHCP mode is not verified'}
    $mode+=[string]$interface[0].Dhcp
  }
  if($mode[0] -cne $mode[1]){throw 'Persistent and active DHCP mode disagree'}
  $addresses=@(Read-IPv4Items 'Get-NetIPAddress' @{InterfaceIndex=$index;AddressFamily='IPv4';PolicyStore='PersistentStore'})
  $active=@(Read-IPv4Items 'Get-NetIPAddress' @{InterfaceIndex=$index;AddressFamily='IPv4';PolicyStore='ActiveStore'})
  $routes=@(Read-IPv4Items 'Get-NetRoute' @{InterfaceIndex=$index;AddressFamily='IPv4';DestinationPrefix='0.0.0.0/0';PolicyStore='PersistentStore'})
  $activeRoutes=@(Read-IPv4Items 'Get-NetRoute' @{InterfaceIndex=$index;AddressFamily='IPv4';DestinationPrefix='0.0.0.0/0';PolicyStore='ActiveStore'})
  # Only the exact selected interface key. NameServer empty means automatic;
  # effective DHCP-supplied values can legitimately change after a reload.
  $key='HKLM:\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces\'+([guid]$adapter.InterfaceGuid).ToString('B')
  $registry=Get-ItemProperty -LiteralPath $key -ErrorAction Stop
  $nameServer=[string]$registry.NameServer
  $dns=@()
  if($nameServer.Trim()){
    foreach($entry in ($nameServer.Trim() -split '[,\s]+')){$dns+=Canonical-IPv4 $entry}
    if($dns.Count -gt 16 -or @($dns | Select-Object -Unique).Count -ne $dns.Count){throw 'DNS configuration is not safely restorable'}
    $current=@(Get-DnsClientServerAddress -InterfaceIndex $index -AddressFamily IPv4 -ErrorAction Stop)
    if($current.Count -ne 1 -or ($dns -join ',') -cne (@($current[0].ServerAddresses) -join ',')){
      throw 'Configured DNS does not match effective DNS; policy or another manager may control it'
    }
  }
  $profile=[ordered]@{Mode='Dhcp';Address='';PrefixLength=0;Mask='';Gateway='';GatewayMetric=$null;DnsServers=$dns}
  if($mode[0] -eq 'Enabled'){
    if($addresses.Count -or $routes.Count -or
       @($active | Where-Object { [string]$_.PrefixOrigin -eq 'Manual' }).Count -or
       @($activeRoutes | Where-Object { [string]$_.Protocol -ne 'Dhcp' }).Count){
      throw 'DHCP is combined with manual addresses or non-DHCP default routes; no changes applied'
    }
  }else{
    if($addresses.Count -ne 1 -or $active.Count -ne 1 -or
       [string]$addresses[0].PrefixOrigin -ne 'Manual' -or [string]$active[0].PrefixOrigin -ne 'Manual' -or
       [string]$addresses[0].SuffixOrigin -ne 'Manual' -or [string]$active[0].SuffixOrigin -ne 'Manual' -or
       [string]$active[0].AddressState -ne 'Preferred' -or
       $addresses[0].SkipAsSource -ne $false -or $active[0].SkipAsSource -ne $false -or
       [int]$addresses[0].PrefixLength -lt 1 -or [int]$addresses[0].PrefixLength -gt 32 -or
       [string]$addresses[0].IPAddress -cne [string]$active[0].IPAddress -or
       [int]$addresses[0].PrefixLength -ne [int]$active[0].PrefixLength -or
       $routes.Count -gt 1 -or $activeRoutes.Count -ne $routes.Count){
      throw 'Only one matching ordinary persistent and active static address and at most one default route can be restored'
    }
    $profile.Mode='Static'
    $profile.Address=Canonical-IPv4 ([string]$addresses[0].IPAddress)
    $profile.PrefixLength=[int]$addresses[0].PrefixLength
    $mask=@()
    $bytes=[Net.IPAddress]::Parse($profile.Address).GetAddressBytes()
    $allZero=$true; $allOne=$true
    for($part=0;$part -lt 4;$part++){
      $count=[Math]::Max(0,[Math]::Min(8,$profile.PrefixLength-($part*8)))
      $octet=[int](256-[Math]::Pow(2,8-$count))
      $mask+=$octet
      $hostMask=255-$octet
      $hostBits=$bytes[$part] -band $hostMask
      $allZero=$allZero -and ($hostBits -eq 0)
      $allOne=$allOne -and ($hostBits -eq $hostMask)
    }
    if($profile.PrefixLength -lt 31 -and ($allZero -or $allOne)){throw 'Static address is not restorable as ordinary unicast'}
    $profile.Mask=$mask -join '.'
    if($routes.Count){
      if([string]$routes[0].NextHop -cne [string]$activeRoutes[0].NextHop -or
         [uint16]$routes[0].RouteMetric -ne [uint16]$activeRoutes[0].RouteMetric -or
         [string]$routes[0].Protocol -ne 'NetMgmt' -or [string]$activeRoutes[0].Protocol -ne 'NetMgmt' -or
         [string]$routes[0].Publish -ne 'No' -or [string]$activeRoutes[0].Publish -ne 'No'){
        throw 'Default route has unsupported provenance or inconsistent values'
      }
      $profile.Gateway=Canonical-IPv4 ([string]$routes[0].NextHop)
      if($profile.PrefixLength -eq 32 -or $profile.Gateway -eq $profile.Address){
        throw 'Default gateway is not restorable on the selected prefix'
      }
      $gatewayBytes=[Net.IPAddress]::Parse($profile.Gateway).GetAddressBytes()
      $allZero=$true; $allOne=$true
      for($part=0;$part -lt 4;$part++){
        if(($bytes[$part] -band $mask[$part]) -ne ($gatewayBytes[$part] -band $mask[$part])){
          throw 'Off-link default gateway is not restorable'
        }
        $hostMask=255-$mask[$part]
        $hostBits=$gatewayBytes[$part] -band $hostMask
        $allZero=$allZero -and ($hostBits -eq 0)
        $allOne=$allOne -and ($hostBits -eq $hostMask)
      }
      if($profile.PrefixLength -lt 31 -and ($allZero -or $allOne)){throw 'Default gateway is not ordinary unicast'}
      $profile.GatewayMetric=[uint16]$routes[0].RouteMetric
    }
  }
  return $profile
}
function Native-IPv4([string[]]$Arguments){
  $target=Resolve-IPv4Adapter
  $index=[uint32]$target.ifIndex
  if(!$index){throw 'Selected adapter has no interface index'}
  $argumentsForAdapter=@('interface','ipv4',$Arguments[0],$Arguments[1],"name=$index")
  if($Arguments.Count -gt 2){$argumentsForAdapter+=$Arguments[2..($Arguments.Count-1)]}
  & "$env:SystemRoot\System32\netsh.exe" @argumentsForAdapter | Out-Null
  if($LASTEXITCODE -ne 0){throw 'The selected adapter rejected an IPv4 configuration stage'}
}
function Write-IPv4Profile($profile){
  if($profile.Mode -eq 'Dhcp'){
    Native-IPv4 @('set','address','source=dhcp','store=persistent')
  }else{
    $gateway=if($profile.Gateway){[string]$profile.Gateway}else{'none'}
    $args4=@('set','address','source=static',"address=$($profile.Address)","mask=$($profile.Mask)","gateway=$gateway",'store=persistent')
    if($null -ne $profile.GatewayMetric){$args4+="gwmetric=$($profile.GatewayMetric)"}
    Native-IPv4 $args4
  }
  $dns=@($profile.DnsServers)
  if(!$dns.Count){Native-IPv4 @('set','dnsservers','source=dhcp')}
  else{
    Native-IPv4 @('set','dnsservers','source=static',"address=$($dns[0])",'validate=no')
    for($n=1;$n -lt $dns.Count;$n++){
      Native-IPv4 @('add','dnsservers',"address=$($dns[$n])","index=$($n+1)",'validate=no')
    }
  }
}
function Confirm-IPv4Profile($expected){
  for($attempt=0;$attempt -lt 6;$attempt++){
    try {
      $actual=Read-IPv4Profile
      if($actual.Mode -ceq $expected.Mode -and $actual.Address -ceq $expected.Address -and
         $actual.PrefixLength -eq $expected.PrefixLength -and $actual.Gateway -ceq $expected.Gateway -and
         ($null -eq $expected.GatewayMetric -or $actual.GatewayMetric -eq $expected.GatewayMetric) -and
         (@($actual.DnsServers) -join ',') -ceq (@($expected.DnsServers) -join ',')){return}
    }catch{
      if($attempt -eq 5){throw}
    }
    if($attempt -lt 5){Start-Sleep -Milliseconds 300}
  }
  throw 'Persistent or effective IPv4 readback disagrees'
}
function Invoke-IPv4Transaction($wanted){
  $before=Read-IPv4Profile
  try{
    Write-IPv4Profile $wanted
    Confirm-IPv4Profile $wanted
    return Get-IPv4Result
  }catch{
    $reason=$_.Exception.Message
    try{
      Write-IPv4Profile $before
      Confirm-IPv4Profile $before
    }catch{
      throw "IPv4 update failed; selected-adapter rollback could not be verified. Inspect before retrying. Initial error: $reason"
    }
    throw "IPv4 update failed and the selected adapter's previous configuration was verified after rollback. Initial error: $reason"
  }
}
function Get-IPv4Result {
  $adapter=Resolve-IPv4Adapter
  $interface=Get-NetIPInterface -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4
  $addresses=@(Read-IPv4Items 'Get-NetIPAddress' @{InterfaceIndex=$adapter.ifIndex;AddressFamily='IPv4'} | ForEach-Object { @{Address=$_.IPAddress;PrefixLength=$_.PrefixLength;Origin=[string]$_.PrefixOrigin} })
  $routes=@(Read-IPv4Items 'Get-NetRoute' @{InterfaceIndex=$adapter.ifIndex;AddressFamily='IPv4';DestinationPrefix='0.0.0.0/0'} | ForEach-Object { @{Gateway=$_.NextHop;Metric=$_.RouteMetric} })
  $dns=@((Get-DnsClientServerAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4).ServerAddresses)
  return @{Mode=$(if([string]$interface.Dhcp -eq 'Enabled'){'Dhcp'}else{'Static'});Addresses=$addresses;DefaultRoutes=$routes;DnsServers=$dns;Persistent=$true}
}
if($r.Action -eq 'Update'){
  $s=$r.Settings
  $wanted=[ordered]@{Mode=[string]$s.Mode;Address=[string]$s.Address;PrefixLength=[int]$s.PrefixLength;
    Mask=[string]$s.Mask;Gateway=[string]$s.Gateway;GatewayMetric=$null;DnsServers=@($s.DnsServers | Where-Object { $_ })}
  # Keep this adapter's concurrent Guest Tool transactions from interleaving.
  $guid=([guid]$r.AdapterName).ToString('D')
  $mutex=[Threading.Mutex]::new($false, 'Global\NanaBox.GuestIPv4.'+$guid)
  $held=$false
  try{
    try{$held=$mutex.WaitOne(5000)}catch [Threading.AbandonedMutexException]{
      $held=$true
      throw 'A previous IPv4 update did not close cleanly; inspect the adapter before retrying'
    }
    if(!$held){throw 'Another IPv4 update is in progress for this adapter'}
    $result=Invoke-IPv4Transaction $wanted
  }finally{
    if($held){$mutex.ReleaseMutex()}
    $mutex.Dispose()
  }
}else{$result=Get-IPv4Result}
$result | ConvertTo-Json -Depth 8 -Compress
)NANABOX";
#endif

Json GuestIPv4Dispatch(std::string const& action,Json const& settings)
{
    if(action!="Query"&&action!="Update")GuestFail("Unsupported guest IPv4 operation");
    if(action=="Query")Fields(settings,{"AdapterMac"});
    auto mac=Mac(settings.at("AdapterMac").get<std::string>());
    if(mac=="000000000000"||(std::stoi(mac.substr(0,2),nullptr,16)&1))GuestFail("A unicast adapter MAC is required");
    auto adapter=GuestIPv4Adapter(mac);
    auto normalized=action=="Update"?GuestIPv4Normalize(settings):Json::object();
    Json result;
#ifdef _WIN32
    result=Json::parse(RunWindowsNetwork(WINDOWS_GUEST_IPV4,{{"AdapterMac",mac},
        {"AdapterName",adapter.at("Name")},{"Action",action},{"Settings",normalized}}));
#else
    auto dev=adapter.at("Name").get<std::string>();
    if(action=="Update")
    {
        if(!GuestIPv4Capabilities().at("Static").get<bool>())GuestFail("Runtime IPv4 configuration requires the guest ip utility");
        if(normalized.at("Mode")!="Static")GuestFail("DHCP configuration requires a supported guest network manager; no changes applied");
        if(!normalized.at("AllowNonPersistent").get<bool>())GuestFail("Linux runtime static IPv4 requires AllowNonPersistent=true");
        if(!normalized.at("DnsServers").empty())GuestFail("Runtime Linux DNS configuration is unsupported; no changes applied");
        auto address=normalized.at("Address").get<std::string>();
        auto cidr=address+"/"+Scalar(normalized.at("PrefixLength"));
        // Resolve by MAC again before mutating; interface indices/names are not stable identities.
        auto current=GuestIPv4Adapter(mac);
        if(current.at("Name")!=dev||current.at("Index")!=adapter.at("Index"))GuestFail("Guest adapter identity changed");
        auto before=Json::parse(RunNetworkCommand({"ip","-4","-j","address","show","dev",dev}));
        if(before.size()!=1)GuestFail("Cannot snapshot selected guest IPv4 interface");
        try
        {
        RunNetworkCommand({"ip","-4","address","replace",cidr,"dev",dev});
        RunNetworkCommand({"ip","link","set","dev",dev,"up"});
        auto gateway=normalized.at("Gateway").get<std::string>();
        RunNetworkCommand({"ip","-4","route","flush","default","dev",dev});
        if(!gateway.empty())RunNetworkCommand({"ip","-4","route","add","default","via",gateway,"dev",dev});
        for(auto const& old:before.at(0).at("addr_info"))
        {
            auto oldCidr=old.at("local").get<std::string>()+"/"+Scalar(old.at("prefixlen"));
            if(oldCidr!=cidr)RunNetworkCommand({"ip","-4","address","del",oldCidr,"dev",dev});
        }
        adapter=GuestIPv4Adapter(mac);
        bool found=false;
        for(auto const& entry:adapter.at("Addresses"))
            if(entry.at("Family")=="IPv4"&&entry.at("Address")==address&&entry.at("PrefixLength")==normalized.at("PrefixLength"))found=true;
        if(!found)GuestFail("Requested guest IPv4 address did not converge");
        }
        catch(std::exception const& error)
        {
            throw std::runtime_error(std::string("Runtime IPv4 configuration failed; changes may be partial. Query current state before retrying: ")+error.what());
        }
    }
    Json addresses=Json::array();
    for(auto const& entry:adapter.at("Addresses"))if(entry.at("Family")=="IPv4")addresses.push_back(entry);
    result={{"Mode","Unknown"},{"Addresses",addresses},{"Persistent",false},
        {"Warning","Runtime state only. DHCP ownership cannot be inferred from addresses; a guest network manager or DHCP client may overwrite changes. DNS is unchanged."}};
    if(GuestIPv4Capabilities().at("Static").get<bool>())
        result["DefaultRoutes"]=Json::parse(RunNetworkCommand({"ip","-4","-j","route","show","default","dev",dev}));
#endif
    result["AdapterMac"]=mac;result["AdapterName"]=adapter.at("Name");
#ifndef _WIN32
    result["InterfaceIndex"]=adapter.at("Index");
#endif
    result["Capabilities"]=GuestIPv4Capabilities();
    return result;
}
