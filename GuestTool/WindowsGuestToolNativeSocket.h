// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include "WindowsGuestToolNativeRouting.h"
#include <atomic>

namespace NanaBox::GuestToolOwnedUpdate::Routing
{
    // Own one already configured NONBLOCKING stream, adopted only from the
    // existing accepted-parent or exact-runtime host connect call site.
    class AdoptedSocket
    {
        SOCKET Value;
        std::atomic<bool> const& Stop;
        using Clock=Transport::Clock;
        bool Ready(bool writing,Clock::time_point end)const noexcept
        {
            while(!Stop.load())
            {
                const auto now=Clock::now();
                if(now>=end)return false;
                auto const delay=(std::min)(std::chrono::duration_cast<std::chrono::microseconds>(end-now),
                    std::chrono::microseconds(50000));
                timeval timeout{0,static_cast<long>(delay.count())};
                fd_set ready,exception;
                FD_ZERO(&ready);FD_SET(Value,&ready);
                FD_ZERO(&exception);FD_SET(Value,&exception);
                const auto result=::select(0,writing?nullptr:&ready,writing?&ready:nullptr,&exception,&timeout);
                if(result==SOCKET_ERROR||FD_ISSET(Value,&exception))return false;
                if(result>0)return !Stop.load()&&Clock::now()<end&&FD_ISSET(Value,&ready);
            }
            return false;
        }
        template<class Transfer>
        bool Exact(std::size_t count,bool writing,Clock::time_point end,Transfer transfer)noexcept
        {
            if(Value==INVALID_SOCKET||!count||count>Transport::FrameSize)return false;
            std::size_t offset=0;
            while(offset<count)
            {
                if(!Ready(writing,end))return false;
                const auto n=transfer(offset,static_cast<int>(count-offset));
                if(n==SOCKET_ERROR&&::WSAGetLastError()==WSAEWOULDBLOCK)continue;
                if(n<=0)return false;
                offset+=static_cast<std::size_t>(n);
            }
            return !Stop.load()&&Clock::now()<end;
        }
    public:
        AdoptedSocket(SOCKET socket,std::atomic<bool> const& stop):Value(socket),Stop(stop){}
        AdoptedSocket(AdoptedSocket&& other)noexcept:Value(std::exchange(other.Value,INVALID_SOCKET)),Stop(other.Stop){}
        AdoptedSocket(AdoptedSocket const&)=delete;
        ~AdoptedSocket(){Close();}
        bool Read(unsigned char* data,std::size_t count,Clock::time_point end)noexcept
        {
            return Exact(count,false,end,[&](auto offset,int n)
            {return ::recv(Value,reinterpret_cast<char*>(data+offset),n,0);});
        }
        bool Write(unsigned char const* data,std::size_t count,Clock::time_point end)noexcept
        {
            return Exact(count,true,end,[&](auto offset,int n)
            {return ::send(Value,reinterpret_cast<char const*>(data+offset),n,0);});
        }
        bool ShutdownSend()noexcept{return !Stop.load()&&::shutdown(Value,SD_SEND)==0;}
        bool ExpectEof(Clock::time_point end)noexcept
        {
            while(Value!=INVALID_SOCKET&&Ready(false,end))
            {
                char extra{};
                const auto n=::recv(Value,&extra,1,0);
                if(n==SOCKET_ERROR&&::WSAGetLastError()==WSAEWOULDBLOCK)continue;
                return n==0&&!Stop.load()&&Clock::now()<end;
            }
            return false;
        }
        void Close()noexcept
        {
            if(Value!=INVALID_SOCKET)::closesocket(std::exchange(Value,INVALID_SOCKET));
        }
    };
}
#endif
