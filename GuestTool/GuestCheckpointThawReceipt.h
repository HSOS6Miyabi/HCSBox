// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace NanaBox::GuestCheckpoint
{
    inline bool ValidThawWitnessNonce(std::string const& nonce) noexcept
    {
        return nonce.size()==64&&std::all_of(nonce.begin(),nonce.end(),[](char value)
            {return(value>='0'&&value<='9')||(value>='a'&&value<='f');});
    }

    inline bool ValidThawWitnessEpoch(std::string const& epoch) noexcept
    {
        if(epoch.size()!=36||epoch=="00000000-0000-0000-0000-000000000000")return false;
        for(std::size_t i=0;i<epoch.size();++i)
        {
            auto c=epoch[i];
            if(i==8||i==13||i==18||i==23){if(c!='-')return false;}
            else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
        }
        return true;
    }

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

        // Observation only. The high-entropy operation nonce is not a thaw
        // capability. Only successful token-authenticated Thaw records a
        // receipt, and observing it cannot mint, prolong or replay a thaw.
        bool Observed(std::string const& epoch,std::string const& nonce,bool unavailable,
            Clock::time_point now=Clock::now()) const noexcept
        {
            return !unavailable&&now<Expires&&!Token.empty()&&ValidThawWitnessNonce(nonce)&&
                epoch==Epoch&&nonce==Nonce;
        }
    };
}
