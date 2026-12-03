// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnNetworkOwnership.h"
#include "HcsContainerRegistryDevices.h"
#include <optional>
#include <set>
#include <vector>
#include <stdexcept>
#include <cstdint>

namespace NanaBox::ContainerOptions
{
using Json=nlohmann::json;
inline void Require(bool value,char const* message){if(!value)throw std::invalid_argument(message);}
inline void Keys(Json const& value,std::initializer_list<char const*> keys)
{Require(value.is_object()&&value.size()==keys.size(),"Invalid container option fields");for(auto key:keys)Require(value.contains(key),"Missing container option field");}
inline std::uint64_t Unsigned(Json const& value,std::uint64_t maximum)
{
    Require(value.is_number_integer()&&(!value.is_number_integer()||value.is_number_unsigned()||value.get<std::int64_t>()>=0),"Expected a nonnegative integer");
    auto result=value.get<std::uint64_t>();Require(result<=maximum,"Container option value exceeds its bound");return result;
}
inline std::string Guid(Json const& value)
{
    Require(value.is_string(),"Expected a GUID");auto result=HcnNetworkOwnership::GuidKey(value.get<std::string>());
    Require(!result.empty(),"Expected a nonzero GUID");return result;
}
inline std::vector<std::string> CanonicalIds(std::vector<std::string> const& values)
{std::vector<std::string> result;for(auto const& value:values)result.push_back(Guid(value));return result;}
}
#include "HcsContainerMappedResources.h"
namespace NanaBox::ContainerOptions
{
enum class CpuMode { Default, Count, Maximum, Weight };
struct Processor {CpuMode Mode=CpuMode::Default;std::uint32_t Value=0;};
struct Networking
{
    std::string NamespaceId;
    std::vector<std::string> EndpointIds,DnsSearchList;
    bool AllowUnqualifiedDnsQuery=false;
};
enum class SocketAcl { SystemOnly, AdministratorsAndSystem };
struct HvSocket
{
    SocketAcl Acl=SocketAcl::SystemOnly;
    std::vector<std::string> ServiceIds;
    bool EnablePowerShellDirect=false;
};
struct Options
{
    MappedResources Mappings;
    ContainerExtras::Settings Extras;
    Processor Cpu;
    std::optional<Networking> Network;
    std::optional<HvSocket> Socket;
    bool Configured()const noexcept{return Mappings.Configured()||Extras.Configured()||Cpu.Mode!=CpuMode::Default||Network.has_value()||Socket.has_value();}
};
inline void DnsSuffix(std::string const& value)
{
    Require(!value.empty()&&value.size()<=253,"Invalid DNS suffix");std::size_t start=0;
    while(start<value.size())
    {
        auto end=value.find('.',start);if(end==value.npos)end=value.size();auto length=end-start;
        Require(length&&length<=63&&value[start]!='-'&&value[end-1]!='-',"Invalid DNS suffix label");
        for(auto i=start;i<end;++i){auto c=value[i];Require((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-',"Use ASCII DNS suffixes");}
        start=end+1;
    }
    Require(value.back()!='.',"DNS suffix must not have a trailing dot");
}
inline void Validate(Options const& value)
{
    ValidateMappings(value.Mappings);
    (void)ContainerExtras::Describe(value.Extras);
    switch(value.Cpu.Mode)
    {
        case CpuMode::Default:Require(value.Cpu.Value==0,"Default CPU mode has no value");break;
        case CpuMode::Count:Require(value.Cpu.Value>=1&&value.Cpu.Value<=65535,"CPU count must be between 1 and 65535");break;
        case CpuMode::Maximum:case CpuMode::Weight:Require(value.Cpu.Value<=10000,"CPU maximum and weight range is 0 through 10000");break;
        default:throw std::invalid_argument("Invalid CPU mode");
    }
    if(value.Network)
    {
        auto const& network=*value.Network;(void)Guid(network.NamespaceId);
        Require(!network.EndpointIds.empty()&&network.EndpointIds.size()<=32,"Select 1 through 32 owned endpoints");
        std::set<std::string> unique;
        for(auto const& id:network.EndpointIds)Require(unique.emplace(Guid(id)).second,"Duplicate network endpoint");
        Require(network.DnsSearchList.size()<=8,"At most eight DNS suffixes are supported");unique.clear();
        for(auto suffix:network.DnsSearchList)
        {DnsSuffix(suffix);std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});Require(unique.emplace(suffix).second,"Duplicate DNS suffix");}
    }
    if(value.Socket)
    {
        auto const& socket=*value.Socket;
        Require(socket.Acl==SocketAcl::SystemOnly||socket.Acl==SocketAcl::AdministratorsAndSystem,"Invalid socket ACL profile");
        Require(!socket.ServiceIds.empty()&&socket.ServiceIds.size()<=32,"Select 1 through 32 socket service IDs");
        std::set<std::string> unique;for(auto const& id:socket.ServiceIds)Require(unique.emplace(Guid(id)).second,"Duplicate socket service ID");
        Require(!socket.EnablePowerShellDirect||socket.Acl==SocketAcl::AdministratorsAndSystem,"PowerShell Direct requires the explicit administrator access profile");
    }
}
inline Options Parse(Json const& value)
{
    bool mapped=value.contains("MappedResources");
    bool extended=value.contains("RegistryChanges")||value.contains("AssignedDevices")||value.contains("AdditionalDeviceNamespace");
    if(mapped&&extended)Keys(value,{"Processor","Networking","HvSocket","MappedResources","RegistryChanges","AssignedDevices","AdditionalDeviceNamespace"});
    else if(mapped)Keys(value,{"Processor","Networking","HvSocket","MappedResources"});
    else if(extended)Keys(value,{"Processor","Networking","HvSocket","RegistryChanges","AssignedDevices","AdditionalDeviceNamespace"});
    else Keys(value,{"Processor","Networking","HvSocket"});
    Options result;
    if(mapped)result.Mappings=ParseMappings(value.at("MappedResources"));
    if(extended)result.Extras=ContainerExtras::Parse({{"RegistryChanges",value.at("RegistryChanges")},{"AssignedDevices",value.at("AssignedDevices")},{"AdditionalDeviceNamespace",value.at("AdditionalDeviceNamespace")}});
    auto const& cpu=value.at("Processor");Keys(cpu,{"Mode","Value"});Require(cpu.at("Mode").is_string(),"CPU mode must be text");
    auto mode=cpu.at("Mode").get<std::string>();
    if(mode=="Default")result.Cpu.Mode=CpuMode::Default;else if(mode=="Count")result.Cpu.Mode=CpuMode::Count;
    else if(mode=="Maximum")result.Cpu.Mode=CpuMode::Maximum;else if(mode=="Weight")result.Cpu.Mode=CpuMode::Weight;else throw std::invalid_argument("Unknown CPU mode");
    result.Cpu.Value=static_cast<std::uint32_t>(Unsigned(cpu.at("Value"),65535));
    if(!value.at("Networking").is_null())
    {
        auto const& n=value.at("Networking");Keys(n,{"NamespaceId","EndpointIds","DnsSearchList","AllowUnqualifiedDnsQuery"});Networking network;
        network.NamespaceId=Guid(n.at("NamespaceId"));
        Require(n.at("EndpointIds").is_array()&&n.at("DnsSearchList").is_array()&&n.at("AllowUnqualifiedDnsQuery").is_boolean(),"Invalid networking option types");
        for(auto const& id:n.at("EndpointIds"))network.EndpointIds.push_back(Guid(id));
        for(auto const& suffix:n.at("DnsSearchList")){Require(suffix.is_string(),"DNS suffix must be text");network.DnsSearchList.push_back(suffix.get<std::string>());}
        network.AllowUnqualifiedDnsQuery=n.at("AllowUnqualifiedDnsQuery").get<bool>();result.Network=std::move(network);
    }
    if(!value.at("HvSocket").is_null())
    {
        auto const& h=value.at("HvSocket");Keys(h,{"AclProfile","ServiceIds","EnablePowerShellDirect"});HvSocket socket;
        Require(h.at("AclProfile").is_string()&&h.at("ServiceIds").is_array()&&h.at("EnablePowerShellDirect").is_boolean(),"Invalid socket option types");
        if(h.at("AclProfile")=="SystemOnly")socket.Acl=SocketAcl::SystemOnly;
        else if(h.at("AclProfile")=="AdministratorsAndSystem")socket.Acl=SocketAcl::AdministratorsAndSystem;
        else throw std::invalid_argument("Unknown socket ACL profile");
        for(auto const& id:h.at("ServiceIds"))socket.ServiceIds.push_back(Guid(id));
        socket.EnablePowerShellDirect=h.at("EnablePowerShellDirect").get<bool>();result.Socket=std::move(socket);
    }
    Validate(result);return result;
}
inline Json Describe(Options const& value)
{
    Validate(value);char const* mode=value.Cpu.Mode==CpuMode::Count?"Count":value.Cpu.Mode==CpuMode::Maximum?"Maximum":value.Cpu.Mode==CpuMode::Weight?"Weight":"Default";
    Json result{{"Processor",{{"Mode",mode},{"Value",value.Cpu.Value}}},{"Networking",nullptr},{"HvSocket",nullptr}};
    if(value.Network){auto const& n=*value.Network;result["Networking"]={{"NamespaceId",Guid(n.NamespaceId)},{"EndpointIds",CanonicalIds(n.EndpointIds)},{"DnsSearchList",n.DnsSearchList},{"AllowUnqualifiedDnsQuery",n.AllowUnqualifiedDnsQuery}};}
    if(value.Socket){auto const& h=*value.Socket;result["HvSocket"]={{"AclProfile",h.Acl==SocketAcl::SystemOnly?"SystemOnly":"AdministratorsAndSystem"},{"ServiceIds",CanonicalIds(h.ServiceIds)},{"EnablePowerShellDirect",h.EnablePowerShellDirect}};}
    if(value.Mappings.Configured())result["MappedResources"]=DescribeMappings(value.Mappings);
    if(value.Extras.Configured()){auto extras=ContainerExtras::Describe(value.Extras);for(auto const& [key,entry]:extras.items())result[key]=entry;}
    return result;
}
struct Support {bool BasicQueryVerified=false,Schema21=false,ScopedApi=false;std::uint32_t Build=0,LogicalProcessors=0;bool Schema22Verified=false,Schema23Verified=false;};
inline void RequireSupported(Options const& value,Support const& host)
{
    Validate(value);ContainerExtras::RequireNativeNamespaceContract(value.Extras);if(!value.Configured())return;
    ContainerExtras::Supported(host.Build>=17763&&host.BasicQueryVerified&&host.Schema21&&host.ScopedApi,"Unsupported: container options require verified HCS 2.1 and scoped native support");
    ContainerExtras::Supported(ContainerExtras::SchemaMinor(value.Extras)<2||host.Schema22Verified,"Unsupported: selected device type requires advertised HCS schema 2.2");
    ContainerExtras::Supported(value.Extras.Extensions.empty()||(host.Schema23Verified&&host.Build>=20348),"Unsupported: additional device namespace requires advertised HCS schema 2.3 and Windows build 20348 or later");
    if(value.Cpu.Mode==CpuMode::Count)Require(host.LogicalProcessors&&value.Cpu.Value<=host.LogicalProcessors,"CPU count exceeds the verified host logical processor count");
}
inline Json Native(Options const& value)
{
    Validate(value);Json result=ContainerExtras::Native(value.Extras);
    if(value.Cpu.Mode==CpuMode::Count)result["Processor"]={{"Count",value.Cpu.Value}};
    if(value.Cpu.Mode==CpuMode::Maximum)result["Processor"]={{"Maximum",static_cast<std::int64_t>(value.Cpu.Value)}};
    if(value.Cpu.Mode==CpuMode::Weight)result["Processor"]={{"Weight",static_cast<std::int64_t>(value.Cpu.Value)}};
    if(value.Network)
    {
        auto const& n=*value.Network;std::string dns;
        for(auto const& suffix:n.DnsSearchList){if(!dns.empty())dns+=',';dns+=suffix;}
        result["Networking"]={{"Namespace",Guid(n.NamespaceId)},{"NetworkAdapters",CanonicalIds(n.EndpointIds)},{"AllowUnqualifiedDnsQuery",n.AllowUnqualifiedDnsQuery},{"DnsSearchList",dns}};
    }
    if(value.Socket)
    {
        auto const& h=*value.Socket;auto acl=h.Acl==SocketAcl::SystemOnly?"D:P(A;;GA;;;SY)":"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
        Json services=Json::object();for(auto const& id:h.ServiceIds)services[Guid(id)]={{"BindSecurityDescriptor",acl},{"ConnectSecurityDescriptor",acl},{"AllowWildcardBinds",false}};
        result["HvSocket"]={{"EnablePowerShellDirect",h.EnablePowerShellDirect},{"Config",{{"DefaultBindSecurityDescriptor",acl},{"DefaultConnectSecurityDescriptor",acl},{"ServiceTable",std::move(services)}}}};
    }
    return result;
}
}
