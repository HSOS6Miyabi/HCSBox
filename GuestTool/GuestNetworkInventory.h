// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <map>
#include <string>
#include <vector>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <cerrno>
#endif

namespace NanaBox::GuestNetworkInventory
{
using Json=nlohmann::json;
inline std::string Mac(unsigned char const* bytes,size_t size)
{
    if(size!=6)return {};
    constexpr char hex[]="0123456789ABCDEF";std::string result;
    for(size_t i=0;i<size;++i){if(i)result+='-';result+=hex[bytes[i]>>4];result+=hex[bytes[i]&15];}
    return result;
}
inline int Prefix(unsigned char const* bytes,size_t size)
{
    int count=0;bool zero=false;
    for(size_t i=0;i<size;++i)for(unsigned bit=128;bit;bit>>=1)
    {if(bytes[i]&bit){if(zero)return -1;++count;}else zero=true;}
    return count;
}
inline Json Address(sockaddr const* address,int prefix)
{
    if(!address||(address->sa_family!=AF_INET&&address->sa_family!=AF_INET6))return nullptr;
    if(prefix>(address->sa_family==AF_INET?32:128))prefix=-1;
    char text[INET6_ADDRSTRLEN]{};void const* raw=nullptr;unsigned scope=0;
    if(address->sa_family==AF_INET)raw=&reinterpret_cast<sockaddr_in const*>(address)->sin_addr;
    else{auto ipv6=reinterpret_cast<sockaddr_in6 const*>(address);raw=&ipv6->sin6_addr;scope=ipv6->sin6_scope_id;}
    if(!::inet_ntop(address->sa_family,raw,text,sizeof(text)))return nullptr;
    return {{"Family",address->sa_family==AF_INET?"IPv4":"IPv6"},{"Address",text},
        {"PrefixLength",prefix<0?Json(nullptr):Json(prefix)},{"ScopeId",scope}};
}
inline Json Query()
{
    Json interfaces=Json::array();bool complete=true;unsigned addressCount=0;
#ifdef _WIN32
    std::vector<unsigned char> buffer(16384);ULONG bytes=static_cast<ULONG>(buffer.size());DWORD error=ERROR_BUFFER_OVERFLOW;
    for(unsigned attempt=0;attempt<3;++attempt)
    {
        error=::GetAdaptersAddresses(AF_UNSPEC,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER,
            nullptr,reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()),&bytes);
        if(error!=ERROR_BUFFER_OVERFLOW)break;
        if(bytes>1024*1024||bytes<sizeof(IP_ADAPTER_ADDRESSES))break;
        buffer.resize(bytes);
    }
    if(error==ERROR_NO_DATA)return {{"Available",true},{"Complete",true},{"Interfaces",interfaces}};
    if(error!=NO_ERROR)return {{"Available",false},{"Complete",false},{"ErrorCode",error},{"Interfaces",interfaces}};
    for(auto adapter=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());adapter;adapter=adapter->Next)
    {
        if(interfaces.size()>=128){complete=false;break;}
        auto length=adapter->AdapterName?strnlen_s(adapter->AdapterName,128):0;
        if(!length||length==128){complete=false;continue;}
        Json item={{"Name",std::string(adapter->AdapterName,length)},{"Index",adapter->IfIndex},
            {"Up",adapter->OperStatus==IfOperStatusUp},{"Loopback",adapter->IfType==IF_TYPE_SOFTWARE_LOOPBACK},
            {"MacAddress",Mac(adapter->PhysicalAddress,adapter->PhysicalAddressLength)},{"Addresses",Json::array()}};
        unsigned entries=0;
        for(auto entry=adapter->FirstUnicastAddress;entry;entry=entry->Next)
        {
            if(++entries>32||addressCount>=512){complete=false;break;}
            auto address=Address(entry->Address.lpSockaddr,entry->OnLinkPrefixLength);
            if(!address.is_null()){item["Addresses"].push_back(std::move(address));++addressCount;}
        }
        interfaces.push_back(std::move(item));
    }
#else
    ifaddrs* raw=nullptr;
    if(::getifaddrs(&raw))return {{"Available",false},{"Complete",false},{"ErrorCode",errno},{"Interfaces",interfaces}};
    struct Free{ifaddrs* Value;~Free(){::freeifaddrs(Value);}} free{raw};
    std::map<std::string,size_t> names;unsigned entries=0;
    for(auto entry=raw;entry;entry=entry->ifa_next)
    {
        if(++entries>4096){complete=false;break;}
        if(!entry->ifa_name)continue;
        auto length=strnlen(entry->ifa_name,IFNAMSIZ);
        if(!length||length==IFNAMSIZ){complete=false;continue;}
        std::string name(entry->ifa_name,length);auto found=names.find(name);
        if(found==names.end())
        {
            if(names.size()>=128){complete=false;continue;}
            found=names.emplace(name,interfaces.size()).first;
            interfaces.push_back({{"Name",name},{"Index",::if_nametoindex(name.c_str())},
                {"Up",bool(entry->ifa_flags&IFF_UP)},{"Loopback",bool(entry->ifa_flags&IFF_LOOPBACK)},
                {"MacAddress",""},{"Addresses",Json::array()}});
        }
        auto& item=interfaces.at(found->second);auto address=entry->ifa_addr;if(!address)continue;
        if(address->sa_family==AF_PACKET)
        {auto link=reinterpret_cast<sockaddr_ll const*>(address);if(link->sll_hatype==1)item["MacAddress"]=Mac(link->sll_addr,link->sll_halen);continue;}
        if(address->sa_family!=AF_INET&&address->sa_family!=AF_INET6)continue;
        if(item["Addresses"].size()>=32||addressCount>=512){complete=false;continue;}
        int prefix=-1;
        if(entry->ifa_netmask&&entry->ifa_netmask->sa_family==address->sa_family)
        {
            if(address->sa_family==AF_INET)prefix=Prefix(reinterpret_cast<unsigned char const*>(&reinterpret_cast<sockaddr_in const*>(entry->ifa_netmask)->sin_addr),4);
            else prefix=Prefix(reinterpret_cast<unsigned char const*>(&reinterpret_cast<sockaddr_in6 const*>(entry->ifa_netmask)->sin6_addr),16);
        }
        auto value=Address(address,prefix);
        if(!value.is_null()){item["Addresses"].push_back(std::move(value));++addressCount;}
    }
#endif
    return {{"Available",true},{"Complete",complete},{"Interfaces",interfaces}};
}
}
