// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsMigrationPeerLease.h"
#include <ws2tcpip.h>
#pragma comment(lib,"Ws2_32.lib")

namespace NanaBox::HcsMigration
{
struct PeerEndpoint
{
    std::string Address,ControlPort,MemoryPort;
    static PeerEndpoint Load(std::string const& target)
    {
        HcsLayers::Store store;auto id=CanonicalNativeCheckpointId(target);
        auto path=store.RootPath()/(std::wstring(L"migration-endpoint-")+winrt::to_hstring(id).c_str()+L".json");
        auto pins=CheckpointArtifacts::PinAncestors(path);auto v=Json::parse(RuntimeStorage::ReadProtectedText(path,16384));
        if(!v.is_object()||v.size()!=5||v.at("Version")!=1||v.at("TargetId")!=id)throw winrt::hresult_invalid_argument();
        PeerEndpoint e;e.Address=v.at("Address").get<std::string>();
        if(e.Address.empty()||e.Address.size()>253||e.Address.find('\0')!=e.Address.npos)throw winrt::hresult_invalid_argument();
        auto port=[](Json const& v){auto n=HcsLayers::Unsigned(v);if(!n||n>65535)throw winrt::hresult_invalid_argument();return std::to_string(n);};
        e.ControlPort=port(v.at("ControlPort"));e.MemoryPort=port(v.at("MemoryPort"));
        if(e.ControlPort==e.MemoryPort)throw winrt::hresult_invalid_argument();return e;
    }
};
class PeerWinsock
{
public:
    PeerWinsock(){WSADATA data{};auto error=::WSAStartup(MAKEWORD(2,2),&data);if(error)winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
    ~PeerWinsock(){::WSACleanup();}
};
struct PeerSocket
{
    SOCKET Value=INVALID_SOCKET;
    ~PeerSocket(){if(Value!=INVALID_SOCKET)::closesocket(Value);}
    SOCKET Release(){return std::exchange(Value,INVALID_SOCKET);}
};
inline SOCKET OpenPeerSocket(PeerEndpoint const& endpoint,std::string const& port,bool listen)
{
    addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;hints.ai_protocol=IPPROTO_TCP;
    // Listener binding is a local numeric interface, never a wildcard fallback.
    if(listen)hints.ai_flags=AI_NUMERICHOST;
    addrinfo* addresses=nullptr;auto error=::getaddrinfo(endpoint.Address.c_str(),port.c_str(),&hints,&addresses);
    if(error)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    struct Free{addrinfo* Value;~Free(){::freeaddrinfo(Value);}} free{addresses};
    int last=WSAEADDRNOTAVAIL;
    for(auto a=addresses;a;a=a->ai_next)
    {
        PeerSocket s;s.Value=::socket(a->ai_family,a->ai_socktype,a->ai_protocol);if(s.Value==INVALID_SOCKET){last=::WSAGetLastError();continue;}
        DWORD timeout=30000;::setsockopt(s.Value,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
        ::setsockopt(s.Value,SOL_SOCKET,SO_SNDTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout));
        if(listen)
        {
            BOOL exclusive=TRUE;if(::setsockopt(s.Value,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&exclusive),sizeof(exclusive))==SOCKET_ERROR){last=::WSAGetLastError();continue;}
            if(::bind(s.Value,a->ai_addr,static_cast<int>(a->ai_addrlen))==SOCKET_ERROR||::listen(s.Value,1)==SOCKET_ERROR){last=::WSAGetLastError();continue;}
        }
        else if(::connect(s.Value,a->ai_addr,static_cast<int>(a->ai_addrlen))==SOCKET_ERROR){last=::WSAGetLastError();continue;}
        return s.Release();
    }
    winrt::throw_hresult(HRESULT_FROM_WIN32(last));
}
inline std::shared_ptr<EnrolledTargetLease> ConnectEnrolledTarget(std::string const& targetId)
{
    // Process lifetime winsock outlives retained HCS operations and TLS bridges.
    static auto winsock=new PeerWinsock;(void)winsock;
    auto enrollment=PeerEnrollment::Load(targetId);if(enrollment.Role()!="Source")throw winrt::hresult_access_denied();
    auto endpoint=PeerEndpoint::Load(targetId);
    auto control=AuthenticatedPeerChannel::Connect(OpenPeerSocket(endpoint,endpoint.ControlPort,false),enrollment,ChannelPurpose::Control);
    auto memory=AuthenticatedPeerChannel::Connect(OpenPeerSocket(endpoint,endpoint.MemoryPort,false),enrollment,ChannelPurpose::Memory);
    return std::make_shared<EnrolledTargetLease>(enrollment,std::move(control),std::move(memory));
}
inline void ServeEnrolledTarget(std::string const& targetId)
{
    static auto winsock=new PeerWinsock;(void)winsock;
    auto enrollment=PeerEnrollment::Load(targetId);if(enrollment.Role()!="Destination")throw winrt::hresult_access_denied();
    auto endpoint=PeerEndpoint::Load(targetId);PeerSocket controlListener,memoryListener;
    controlListener.Value=OpenPeerSocket(endpoint,endpoint.ControlPort,true);memoryListener.Value=OpenPeerSocket(endpoint,endpoint.MemoryPort,true);
    auto accept=[](SOCKET listener)
    {
        auto s=::accept(listener,nullptr,nullptr);if(s==INVALID_SOCKET)winrt::throw_hresult(HRESULT_FROM_WIN32(::WSAGetLastError()));return s;
    };
    auto control=AuthenticatedPeerChannel::Accept(accept(controlListener.Value),enrollment,ChannelPurpose::Control);
    auto memory=AuthenticatedPeerChannel::Accept(accept(memoryListener.Value),enrollment,ChannelPurpose::Memory);
    TargetPeerSession session(std::move(enrollment),std::move(control),std::move(memory));
    for(;;)session.ServeOne();
}
}
