// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WindowsGuestToolNativeLifecycle.h"
#include <chrono>

namespace NanaBox::GuestToolOwnedUpdate::Lifecycle
{
    struct AcceptedReceipt
    {
        StageOperation Operation{};
        StageDigest Challenge{};
    };
    struct AcceptedPeer
    {
        // A fresh server-generated identity for this accepted connection, not
        // its reusable SOCKET number and not a value received over the wire.
        StageDigest Connection{};
        bool KernelAuthenticatedParent=false;
    };

    // Transport seam only. A future host must explicitly return the challenge
    // in an acknowledgement frame after reading Acceptance on this same
    // connection. A successful Send/AfterReply, EOF, or a reconnect is never
    // evidence. The current one-request-per-connection route stays unchanged.
    class AcceptedReceiptGate
    {
    public:
        using Clock=std::chrono::steady_clock;
    private:
        StageOperation Bound;
        StageDigest Challenge,Connection;
        Clock::time_point Expires;
        bool Enrolled=false,Spent=false,Accepted=false;
    public:
        AcceptedReceiptGate(StageOperation operation,StageDigest challenge,AcceptedPeer peer,
            Clock::time_point created=Clock::now()) noexcept
            :Bound(operation),Challenge(challenge),Connection(peer.Connection),Expires(created+std::chrono::seconds(10)),
             Enrolled(peer.KernelAuthenticatedParent&&peer.Connection!=StageDigest{}&&challenge!=StageDigest{}&&
                 SameOperation(operation,operation)){}
        AcceptedReceiptGate(AcceptedReceiptGate const&)=delete;
        AcceptedReceiptGate& operator=(AcceptedReceiptGate const&)=delete;
        bool Authenticated()const noexcept{return Accepted;}

        // Only the distinct ACK frame may enter here. Any invalid attempt,
        // timeout or disconnection abandons the offer rather than authorizing
        // a later retry against an uncertain host/guest state transition.
        Ack ConsumeExplicitFrame(AcceptedReceipt const* receipt,AcceptedPeer peer,
            Clock::time_point now=Clock::now()) noexcept
        {
            if(Spent)return Ack::Rejected;
            Spent=true;
            if(!receipt||now>=Expires)return Ack::MissingOrUncertain;
            if(!Enrolled||!peer.KernelAuthenticatedParent||peer.Connection!=Connection||
               receipt->Challenge!=Challenge||!SameOperation(Bound,receipt->Operation))
                return Ack::Rejected;
            Accepted=true;
            return Ack::AuthenticatedAccepted;
        }
    };
}
