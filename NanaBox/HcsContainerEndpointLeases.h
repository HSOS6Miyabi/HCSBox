// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsContainerTypedOptions.h"
#include <limits>

namespace NanaBox::ContainerOptions
{
struct EndpointWitness {std::string Id,NetworkId,NamespaceId,MacAddress;};
inline Json Describe(EndpointWitness const& w)
{return {{"Id",w.Id},{"NetworkId",w.NetworkId},{"NamespaceId",w.NamespaceId},{"MacAddress",w.MacAddress}};}
inline EndpointWitness ParseWitness(Json const& value)
{
    Keys(value,{"Id","NetworkId","NamespaceId","MacAddress"});
    Require(value.at("MacAddress").is_string(),"Invalid endpoint MAC identity");auto mac=value.at("MacAddress").get<std::string>();
    Require(mac.size()==17,"Expected a canonical endpoint MAC identity");
    for(std::size_t i=0;i<mac.size();++i)Require(i%3==2?mac[i]=='-':std::isxdigit(static_cast<unsigned char>(mac[i]))!=0,"Invalid endpoint MAC identity");
    std::transform(mac.begin(),mac.end(),mac.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
    return {Guid(value.at("Id")),Guid(value.at("NetworkId")),Guid(value.at("NamespaceId")),std::move(mac)};
}
inline EndpointWitness NativeWitness(Json const& value,std::string const& id,std::string const& namespaceId)
{
    Require(value.is_object()&&value.value("Owner",std::string())=="NanaBox.ResourceManager","Endpoint is not owned by the resource manager");
    auto result=ParseWitness({{"Id",value.at("ID")},{"NetworkId",value.at("HostComputeNetwork")},{"NamespaceId",value.at("HostComputeNamespace")},{"MacAddress",value.at("MacAddress")}});
    Require(result.Id==Guid(id)&&result.NamespaceId==Guid(namespaceId),"Endpoint association changed");return result;
}
struct EndpointLease {std::string ConsumerId,OwnerSid,NamespaceId;std::vector<EndpointWitness> Endpoints;};
struct EndpointCatalog {std::uint64_t Revision=0;std::vector<EndpointLease> Leases;};
inline Json Describe(EndpointCatalog const& value)
{
    Json rows=Json::array();for(auto const& lease:value.Leases)
    {Json endpoints=Json::array();for(auto const& w:lease.Endpoints)endpoints.push_back(Describe(w));rows.push_back({{"ConsumerId",lease.ConsumerId},{"OwnerSid",lease.OwnerSid},{"NamespaceId",lease.NamespaceId},{"Endpoints",std::move(endpoints)}});}
    return {{"Version",1},{"Revision",value.Revision},{"Leases",std::move(rows)}};
}
inline EndpointCatalog ParseEndpointCatalog(Json const& value)
{
    Keys(value,{"Version","Revision","Leases"});Require(Unsigned(value.at("Version"),1)==1&&value.at("Leases").is_array()&&value.at("Leases").size()<=4096,"Invalid endpoint lease catalog");
    EndpointCatalog result;result.Revision=Unsigned(value.at("Revision"),(std::numeric_limits<std::uint64_t>::max)());
    std::set<std::string> consumers,namespaces,endpoints;
    for(auto const& row:value.at("Leases"))
    {
        Keys(row,{"ConsumerId","OwnerSid","NamespaceId","Endpoints"});EndpointLease lease;
        lease.ConsumerId=Guid(row.at("ConsumerId"));lease.NamespaceId=Guid(row.at("NamespaceId"));
        Require(row.at("OwnerSid").is_string(),"Invalid lease owner");lease.OwnerSid=row.at("OwnerSid").get<std::string>();
        Require(!lease.OwnerSid.empty()&&lease.OwnerSid.size()<=184&&lease.OwnerSid.find('\0')==lease.OwnerSid.npos,"Invalid lease owner");
        Require(consumers.emplace(lease.ConsumerId).second&&namespaces.emplace(lease.NamespaceId).second,"A container namespace cannot be shared implicitly");
        Require(row.at("Endpoints").is_array()&&!row.at("Endpoints").empty()&&row.at("Endpoints").size()<=32,"Invalid endpoint lease count");
        for(auto const& item:row.at("Endpoints")){auto w=ParseWitness(item);Require(w.NamespaceId==lease.NamespaceId&&endpoints.emplace(w.Id).second,"Conflicting endpoint lease");lease.Endpoints.push_back(std::move(w));}
        result.Leases.push_back(std::move(lease));
    }
    return result;
}
inline void ReplaceLease(EndpointCatalog& catalog,std::string const& consumer,std::string const& owner,std::optional<EndpointLease> next)
{
    Require(!owner.empty(),"Missing authenticated endpoint lease owner");auto id=Guid(consumer);
    auto existing=std::find_if(catalog.Leases.begin(),catalog.Leases.end(),[&](auto const& row){return Guid(row.ConsumerId)==id;});
    if(existing!=catalog.Leases.end())Require(existing->OwnerSid==owner,"Endpoint consumer belongs to another owner");
    if(next)Require(Guid(next->ConsumerId)==id&&next->OwnerSid==owner,"Endpoint lease identity mismatch");
    auto candidate=catalog;
    candidate.Leases.erase(std::remove_if(candidate.Leases.begin(),candidate.Leases.end(),[&](auto const& row){return Guid(row.ConsumerId)==id;}),candidate.Leases.end());
    if(next)candidate.Leases.push_back(std::move(*next));
    Require(candidate.Revision!=(std::numeric_limits<std::uint64_t>::max)(),"Endpoint lease revision exhausted");++candidate.Revision;
    catalog=ParseEndpointCatalog(Describe(candidate));
}
inline void RequireResourceUnleased(EndpointCatalog const& catalog,std::string const& kind,std::string const& id)
{
    auto key=Guid(id);
    for(auto const& lease:catalog.Leases)
    {
        if(kind=="Namespace")Require(Guid(lease.NamespaceId)!=key,"HCN namespace has an owned container lease");
        for(auto const& endpoint:lease.Endpoints)
            if(kind=="Endpoint")Require(Guid(endpoint.Id)!=key,"HCN endpoint has an owned container lease");
            else if(kind=="Network")Require(Guid(endpoint.NetworkId)!=key,"HCN network has an owned container lease");
    }
}
class EndpointEffects
{
public:
    virtual ~EndpointEffects()=default;
    virtual EndpointCatalog ReadLocked()=0;
    virtual void SaveLocked(EndpointCatalog const&)=0;
    virtual bool Registered(std::string const& kind,std::string const& id)=0;
    virtual Json QueryNamespace(std::string const&)=0;
    virtual Json QueryEndpoint(std::string const&)=0;
    virtual bool NetworkOwned(std::string const&)=0;
};
inline EndpointLease PrepareLease(EndpointEffects& effects,Networking const& network,std::string const& consumer,std::string const& owner,std::vector<std::string> const& allowedContainers={})
{
    auto ns=Guid(network.NamespaceId);Require(effects.Registered("Namespace",ns),"Select a registered HCN namespace");
    auto properties=effects.QueryNamespace(ns);
    Require(properties.is_object()&&Guid(properties.at("ID"))==ns&&properties.value("Type",std::string())=="Host","Select an owned host HCN namespace");
    std::set<std::string> members,selected;for(auto const& id:network.EndpointIds)selected.emplace(Guid(id));
    auto const& resources=properties.at("Resources");Require(resources.is_array()&&resources.size()<=64,"HCN namespace membership is unavailable or too large");
    for(auto const& resource:resources)
    {
        Keys(resource,{"Type","Data"});Require(resource.at("Type").is_string(),"Invalid HCN namespace member");
        auto id=Guid(resource.at("Data").at("ID"));
        if(resource.at("Type")=="Endpoint")Require(members.emplace(id).second,"Duplicate namespace endpoint membership");
        else if(resource.at("Type")=="Container")Require(std::any_of(allowedContainers.begin(),allowedContainers.end(),[&](auto const& allowed){return Guid(allowed)==id;}),"HCN namespace has an unknown container consumer");
        else throw std::invalid_argument("Unknown HCN namespace resource");
    }
    Require(members==selected,"Select the complete owned endpoint membership; implicit interfaces are blocked");
    EndpointLease lease{Guid(consumer),owner,ns,{}};
    for(auto const& endpoint:network.EndpointIds)
    {
        auto id=Guid(endpoint);Require(effects.Registered("Endpoint",id),"Select registered HCN endpoints");
        auto witness=NativeWitness(effects.QueryEndpoint(id),id,ns);Require(effects.NetworkOwned(witness.NetworkId),"Endpoint network is not an owned persistent NanaBox network");
        lease.Endpoints.push_back(std::move(witness));
    }
    return lease;
}
inline void RequireLease(EndpointEffects& effects,Networking const& network,std::string const& consumer,std::string const& owner,std::vector<std::string> const& allowedContainers={})
{
    auto fresh=PrepareLease(effects,network,consumer,owner,allowedContainers);auto catalog=effects.ReadLocked();
    auto row=std::find_if(catalog.Leases.begin(),catalog.Leases.end(),[&](auto const& r){return r.ConsumerId==fresh.ConsumerId&&r.OwnerSid==owner;});
    Require(row!=catalog.Leases.end()&&row->NamespaceId==fresh.NamespaceId&&row->Endpoints.size()==fresh.Endpoints.size(),"Container networking lease needs recovery");
    for(std::size_t i=0;i<fresh.Endpoints.size();++i)Require(Describe(row->Endpoints[i])==Describe(fresh.Endpoints[i]),"Owned endpoint identity changed");
}
}
