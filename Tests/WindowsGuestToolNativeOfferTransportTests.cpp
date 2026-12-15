// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Real private UNIX socket pairs only: no listeners, routes, or services.
#include "../GuestTool/WindowsGuestToolNativeOfferTransport.h"
#include <cassert>
#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace NanaBox::GuestToolOwnedUpdate;
using namespace NanaBox::GuestToolOwnedUpdate::Transport;
using namespace std::chrono;

struct PairStream
{
    int Socket;
    explicit PairStream(int fd):Socket(fd){}
    PairStream(PairStream const&)=delete;
    PairStream(PairStream&& other) noexcept:Socket(std::exchange(other.Socket,-1)){}
    ~PairStream(){Close();}
    void Close() noexcept{if(Socket>=0)::close(std::exchange(Socket,-1));}
    bool Transfer(unsigned char* out,unsigned char const* in,std::size_t size,Clock::time_point end)
    {
        auto const sending=in!=nullptr;
        while(size)
        {
            auto left=ceil<milliseconds>(end-Clock::now());
            if(left<=milliseconds::zero())return false;
            pollfd p{Socket,static_cast<short>(sending?POLLOUT:POLLIN),0};
            if(int r=::poll(&p,1,static_cast<int>(left.count()));r<=0)
            {if(r<0&&errno==EINTR)continue;return false;}
            auto n=sending?::send(Socket,in,size,MSG_NOSIGNAL) : ::recv(Socket,out,size,0);
            if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
            if(n<=0)return false;
            if(sending)in+=n;else out+=n;
            size-=static_cast<std::size_t>(n);
        }
        return true;
    }
    bool ShutdownSend(){return ::shutdown(Socket,SHUT_WR)==0;}
    bool ExpectEof(Clock::time_point end)
    {
        for(;;)
        {
            auto left=ceil<milliseconds>(end-Clock::now());
            if(left<=milliseconds::zero())return false;
            pollfd p{Socket,POLLIN,0};int ready=::poll(&p,1,static_cast<int>(left.count()));
            if(ready<0&&errno==EINTR)continue;
            if(ready<=0)return false;
            unsigned char byte{};
            auto n=::recv(Socket,&byte,1,0);
            if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
            return n==0;
        }
    }
    bool Write(unsigned char const* data,std::size_t size,Clock::time_point end)
    {return Transfer(nullptr,data,size,end);}
    bool Read(unsigned char* data,std::size_t size,Clock::time_point end)
    {return Transfer(data,nullptr,size,end);}
};
int main()
{
    Frame offer{};
    offer.Runtime[0]=9;
    offer.Receipt.Operation.Operation[0]=1;
    offer.Receipt.Operation.ManifestHash[0]=2;
    offer.Receipt.Operation.OwnerPid=0x123456789abcdef0ull;
    offer.Receipt.Operation.OwnerCreationTime=0xfedcba9876543210ull;
    offer.Receipt.Challenge[0]=3;
    Lifecycle::AcceptedPeer peer{};
    peer.Connection[0]=8;peer.KernelAuthenticatedParent=true;
    for(unsigned scenario=0;scenario<14;++scenario)
    {
        int pair[2]{};
        assert(::socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,pair)==0);
        OneStreamOffer guest{PairStream(pair[0])};
        auto expected=offer;
        // In scenario 4 the replay belongs to the previous protected offer.
        if(scenario==4)++expected.Receipt.Challenge[0];
        Binding parent{expected.Runtime,peer};
        if(scenario==9)parent.Peer.KernelAuthenticatedParent=false;
        if(scenario==11)++parent.Runtime[0];
        Result hostResult=Result::Rejected;
        std::thread host([&]
        {
            PairStream stream(pair[1]);
            if(scenario<=1||scenario==10)
            {
                OneStreamOffer channel(std::move(stream));
                auto runtime=offer.Runtime;
                if(scenario==1)++runtime[0];
                hostResult=channel.AcknowledgeOnRuntime(runtime,offer.Receipt.Operation,seconds(2));
                return;
            }
            unsigned char length[4]{};
            FrameBytes arrived{};
            auto const end=Clock::now()+seconds(2);
            if(scenario==9||scenario==11)
            {
                assert(!stream.Read(length,sizeof(length),end));
                return;
            }
            assert(stream.Read(length,sizeof(length),end));
            assert(stream.Read(arrived.data(),arrived.size(),end));
            Frame response;
            assert(Decode(Kind::Offer,arrived,response)&&SameFrame(response,expected));
            if(scenario==8)
            {
                // No receipt: use a non-consuming receive to observe closure.
                assert(!stream.Read(length,sizeof(length),end));
                return;
            }
            if(scenario==2)++response.Runtime[0];
            if(scenario==3)++response.Receipt.Operation.OwnerCreationTime;
            if(scenario==4)response=offer;
            const auto body=Encode(scenario==5?Kind::Offer:Kind::ExplicitAck,response);
            length[3]=scenario==6?255:FrameSize;
            assert(stream.Write(length,sizeof(length),end));
            if(scenario==7)assert(stream.Write(body.data(),4,end));
            else if(scenario!=6)assert(stream.Write(body.data(),body.size(),end));
            if(scenario==12)
            {
                const unsigned char trailing=0;
                assert(stream.Write(&trailing,1,end));
                assert(stream.ShutdownSend());
            }
            // Rejected channels close; the peer does not open a replacement.
            if(scenario!=7)assert(!stream.Read(length,sizeof(length),end));
        });

        unsigned observed=0;
        auto consume=[&](auto& gate,auto const& frame,auto const& origin)
        {
            ++observed;
            if(scenario==10)return true; // a lying continuation cannot create ACK evidence
            return gate.ConsumeExplicitFrame(&frame,origin)==Lifecycle::Ack::AuthenticatedAccepted;
        };
        auto result=guest.AcceptOnParent(parent,expected,[]{return true;},consume,
            (scenario==8||scenario==13)?milliseconds(150):seconds(2));
        host.join();
        assert(result==(scenario==0?Result::AckAuthenticated:Result::Rejected));
        assert(observed==((scenario==0||scenario==10)?1u:0u));
        assert(guest.AcceptOnParent(parent,expected,[]{assert(false);return true;},consume)==Result::Rejected);
        if(scenario==0||scenario==10)assert(hostResult==Result::AckSentUnconfirmed);
        else if(scenario==1)assert(hostResult==Result::Rejected);
    }
}
