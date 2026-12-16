// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace NanaBox::GuestBindLeaseEvidence
{
    using Frame=std::array<unsigned char,20>;
    using Cookie=std::uint64_t;
    using Socket=std::tuple<unsigned,unsigned,Cookie>;
    using PendingKey=std::pair<Frame,Cookie>;
    using Pending=std::map<PendingKey,std::chrono::steady_clock::time_point>;
    constexpr bool Known(Cookie cookie) noexcept
    {return cookie!=0&&cookie!=(std::numeric_limits<Cookie>::max)();}
    constexpr Cookie FromDiag(std::uint32_t low,std::uint32_t high) noexcept
    {
        auto value=(static_cast<Cookie>(high)<<32)|low;
        return Known(value)?value:0;
    }
    constexpr unsigned Port(Frame const& frame) noexcept
    {return (static_cast<unsigned>(frame[2])<<8)|frame[3];}
    inline std::set<Frame> Renewals(Pending& pending,std::set<Socket> const& observed,
        std::chrono::steady_clock::time_point now)
    {
        std::set<Frame> requests;
        for(auto it=pending.begin();it!=pending.end();)
        {
            auto const& [frame,cookie]=it->first;
            if(it->second<=now&&(!Known(cookie)||!observed.count({frame[0],Port(frame),cookie})))
            {it=pending.erase(it);continue;}
            requests.insert(frame);++it;
        }
        return requests;
    }
}
