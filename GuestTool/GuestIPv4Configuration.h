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
$adapters=@(Get-NetAdapter -IncludeHidden | Where-Object { (([string]$_.MacAddress)-replace '[:-]','').ToLowerInvariant() -eq $r.AdapterMac })
if($adapters.Count -ne 1){throw 'Expected exactly one adapter matching the MAC address'}
$adapter=$adapters[0]
if(([string]$adapter.InterfaceGuid).Trim('{}') -ne ([string]$r.AdapterName).Trim('{}')){throw 'Adapter identity changed; query again'}
$i=[string]$adapter.ifIndex
function Native([string[]]$Arguments){
  & "$env:SystemRoot\System32\netsh.exe" @Arguments | Out-Null
  if($LASTEXITCODE -ne 0){throw 'IPv4 configuration failed; query current state before retrying (changes may be partial)'}
}
if($r.Action -eq 'Update'){
  $s=$r.Settings
  if($s.Mode -eq 'Dhcp'){
    Native -Arguments @('interface','ipv4','set','address',"name=$i",'source=dhcp','store=persistent')
    Native -Arguments @('interface','ipv4','set','dnsservers',"name=$i",'source=dhcp')
  }else{
    $gateway=if($s.Gateway){[string]$s.Gateway}else{'none'}
    Native -Arguments @('interface','ipv4','set','address',"name=$i",'source=static',"address=$($s.Address)","mask=$($s.Mask)","gateway=$gateway",'store=persistent')
    $dns=@($s.DnsServers)
    if($dns.Count -eq 0){Native -Arguments @('interface','ipv4','set','dnsservers',"name=$i",'source=dhcp')}
    else{
      Native -Arguments @('interface','ipv4','set','dnsservers',"name=$i",'source=static',"address=$($dns[0])",'validate=no')
      for($n=1;$n -lt $dns.Count;$n++){Native -Arguments @('interface','ipv4','add','dnsservers',"name=$i","address=$($dns[$n])","index=$($n+1)",'validate=no')}
    }
  }
}
$interface=Get-NetIPInterface -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4
$addresses=@(Get-NetIPAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 | ForEach-Object { @{Address=$_.IPAddress;PrefixLength=$_.PrefixLength;Origin=[string]$_.PrefixOrigin} })
$routes=@(Get-NetRoute -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4 -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue | ForEach-Object { @{Gateway=$_.NextHop;Metric=$_.RouteMetric} })
$dns=@((Get-DnsClientServerAddress -InterfaceIndex $adapter.ifIndex -AddressFamily IPv4).ServerAddresses)
@{Mode=$(if([string]$interface.Dhcp -eq 'Enabled'){'Dhcp'}else{'Static'});Addresses=$addresses;DefaultRoutes=$routes;DnsServers=$dns;Persistent=$true} | ConvertTo-Json -Depth 8 -Compress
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
    result["Capabilities"]=GuestIPv4Capabilities();
    return result;
}
