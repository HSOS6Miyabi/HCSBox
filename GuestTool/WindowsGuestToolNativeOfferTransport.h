// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeAcceptedReceipt.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <utility>

namespace NanaBox::GuestToolOwnedUpdate::Transport
{
    using RuntimeIdentity=std::array<unsigned char,16>;
    using Clock=Lifecycle::AcceptedReceiptGate::Clock;
    enum class Kind:unsigned char { Offer='O', ExplicitAck='A' };
    enum class Result { Rejected, AckAuthenticated, AckSentUnconfirmed };
    struct Frame
    {
        RuntimeIdentity Runtime{};
        Lifecycle::AcceptedReceipt Receipt{};
    };
    struct Binding
    {
        // Local trusted session state associated with this exact adopted
        // stream: never derive either identity from the submitted frame.
        RuntimeIdentity Runtime{};
        Lifecycle::AcceptedPeer Peer{};
    };
    inline constexpr std::size_t FrameSize=136;
    inline constexpr std::array<unsigned char,4> LengthPrefix{0,0,0,FrameSize};
    using FrameBytes=std::array<unsigned char,FrameSize>;

    inline bool Valid(Frame const& value) noexcept
    {
        return value.Runtime!=RuntimeIdentity{}&&value.Receipt.Challenge!=StageDigest{}&&
            Lifecycle::SameOperation(value.Receipt.Operation,value.Receipt.Operation);
    }
    inline bool SameFrame(Frame const& left,Frame const& right) noexcept
    {
        return left.Runtime==right.Runtime&&left.Receipt.Challenge==right.Receipt.Challenge&&
            Lifecycle::SameOperation(left.Receipt.Operation,right.Receipt.Operation);
    }
    inline FrameBytes Encode(Kind kind,Frame const& value) noexcept
    {
        FrameBytes bytes{'N','B','A','C','K','X',1,static_cast<unsigned char>(kind)};
        auto out=bytes.begin()+8;
        out=std::copy(value.Runtime.begin(),value.Runtime.end(),out);
        out=std::copy(value.Receipt.Operation.Operation.begin(),value.Receipt.Operation.Operation.end(),out);
        out=std::copy(value.Receipt.Operation.ManifestHash.begin(),value.Receipt.Operation.ManifestHash.end(),out);
        auto word=[&](std::uint64_t number)
        {
            for(unsigned i=0;i<8;++i)*out++=static_cast<unsigned char>(number>>(56-8*i));
        };
        word(value.Receipt.Operation.OwnerPid);
        word(value.Receipt.Operation.OwnerCreationTime);
        std::copy(value.Receipt.Challenge.begin(),value.Receipt.Challenge.end(),out);
        return bytes;
    }
    inline bool Decode(Kind kind,FrameBytes const& bytes,Frame& value) noexcept
    {
        constexpr std::array<unsigned char,7> magic{'N','B','A','C','K','X',1};
        if(!std::equal(magic.begin(),magic.end(),bytes.begin())||bytes[7]!=static_cast<unsigned char>(kind))
            return false;
        auto in=bytes.begin()+8;
        auto copy=[&](auto& dest)
        {
            std::copy_n(in,dest.size(),dest.begin());
            in+=dest.size();
        };
        copy(value.Runtime);copy(value.Receipt.Operation.Operation);copy(value.Receipt.Operation.ManifestHash);
        auto word=[&]
        {
            std::uint64_t number=0;
            for(unsigned i=0;i<8;++i)number=(number<<8)|*in++;
            return number;
        };
        value.Receipt.Operation.OwnerPid=word();
        value.Receipt.Operation.OwnerCreationTime=word();
        copy(value.Receipt.Challenge);
        return Valid(value);
    }

    // Stream owns exactly one pre-authenticated socket. Read/Write must read
    // or write the exact supplied byte count by the absolute deadline or
    // return false. ShutdownSend() half-closes the sending direction;
    // ExpectEof() must affirm a peer FIN before the deadline, never treat a
    // timeout as EOF. Close() must be noexcept. No method reconnects.
    template<class Stream> class OneStreamOffer
    {
        Stream Socket;
        bool Spent=false;
        struct CloseOnReturn {Stream& Socket;~CloseOnReturn(){Socket.Close();}};
        bool Write(Kind kind,Frame const& value,Clock::time_point end)
        {
            const auto bytes=Encode(kind,value);
            return Socket.Write(LengthPrefix.data(),LengthPrefix.size(),end)&&
                Socket.Write(bytes.data(),bytes.size(),end);
        }
        bool Read(Kind kind,Frame& value,Clock::time_point end)
        {
            unsigned char prefix[LengthPrefix.size()]{};
            FrameBytes bytes{};
            return Socket.Read(prefix,sizeof(prefix),end)&&
                std::equal(LengthPrefix.begin(),LengthPrefix.end(),prefix)&&
                Socket.Read(bytes.data(),bytes.size(),end)&&Clock::now()<end&&Decode(kind,bytes,value);
        }
        static Clock::time_point End(std::chrono::milliseconds budget)
        {
            return Clock::now()+(std::clamp)(budget,std::chrono::milliseconds::zero(),std::chrono::milliseconds(10000));
        }
    public:
        explicit OneStreamOffer(Stream&& socket):Socket(std::move(socket)){}
        OneStreamOffer(OneStreamOffer const&)=delete;
        OneStreamOffer& operator=(OneStreamOffer const&)=delete;

        // Guest integration point: only an AcceptParent-authenticated core
        // stream with an independently bound runtime may call this. A caller
        // can pass Offer::ExitAfterAccepted as the Consume continuation.
        template<class Ready,class Consume>
        Result AcceptOnParent(Binding const& parent,Frame const& offer,Ready ready,Consume consume,
            std::chrono::milliseconds budget=std::chrono::seconds(10))
        {
            if(Spent)return Result::Rejected;
            Spent=true;
            CloseOnReturn close{Socket};
            if(!parent.Peer.KernelAuthenticatedParent||
               parent.Peer.Connection==StageDigest{}||offer.Runtime!=parent.Runtime||!Valid(offer)||!ready())
                return Result::Rejected;
            auto const end=End(budget);
            Lifecycle::AcceptedReceiptGate gate(offer.Receipt.Operation,offer.Receipt.Challenge,parent.Peer);
            Frame received;
            if(Clock::now()>=end||!Write(Kind::Offer,offer,end)||
               !Read(Kind::ExplicitAck,received,end)||!SameFrame(offer,received)||!Socket.ExpectEof(end))
            {
                (void)gate.ConsumeExplicitFrame(nullptr,parent.Peer);
                return Result::Rejected;
            }
            const auto applied=consume(gate,received.Receipt,parent.Peer);
            const auto accepted=gate.Authenticated();
            if(!accepted)(void)gate.ConsumeExplicitFrame(nullptr,parent.Peer);
            return applied&&accepted?Result::AckAuthenticated:Result::Rejected;
        }

        // Host integration point: rely on the existing kernel connection
        // pinned to the selected RuntimeId and validate the operation the
        // host previously submitted. A completed write cannot tell the host
        // that the guest validated the ACK or started the update.
        Result AcknowledgeOnRuntime(RuntimeIdentity const& verifiedRuntime,
            StageOperation const& requested,std::chrono::milliseconds budget=std::chrono::seconds(10))
        {
            if(Spent)return Result::Rejected;
            Spent=true;
            CloseOnReturn close{Socket};
            auto const end=End(budget);
            Frame offer;
            if(verifiedRuntime==RuntimeIdentity{}||Clock::now()>=end||
               !Read(Kind::Offer,offer,end)||offer.Runtime!=verifiedRuntime||
               !Lifecycle::SameOperation(offer.Receipt.Operation,requested)||
               !Write(Kind::ExplicitAck,offer,end)||!Socket.ShutdownSend())return Result::Rejected;
            return Result::AckSentUnconfirmed;
        }
    };
}
