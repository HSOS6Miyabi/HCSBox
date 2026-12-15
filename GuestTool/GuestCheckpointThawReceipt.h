// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace NanaBox::GuestCheckpoint
{
    // One receipt per quiescer/service lifetime; calls are serialized by its
    // existing gate. Do not issue a receipt merely because a lease disappeared.
    class ThawReceipt
    {
    public:
        using Clock=std::chrono::steady_clock;
    private:
        std::string Token,Epoch,Nonce;
        Clock::time_point Expires{};
        bool ExpiredLease=false;
    public:
        void Clear() noexcept {Token.clear();Epoch.clear();Nonce.clear();Expires={};ExpiredLease=false;}
        void Prune(Clock::time_point now=Clock::now()) noexcept
        {if(now>=Expires)Clear();}
        void Remember(std::string&& token,std::string&& epoch,std::string&& nonce,bool expiredLease,
            Clock::time_point now=Clock::now()) noexcept
        {
            Token=std::move(token);Epoch=std::move(epoch);Nonce=std::move(nonce);
            ExpiredLease=expiredLease;Expires=now+std::chrono::seconds(90);
        }
        std::optional<bool> Replay(std::string const& token,std::string const& epoch,std::string const& nonce,
            bool unavailable,Clock::time_point now=Clock::now()) noexcept
        {
            Prune(now);
            if(unavailable||Token.empty()||token!=Token||epoch!=Epoch||nonce!=Nonce)return std::nullopt;
            return ExpiredLease;
        }
    };
}
