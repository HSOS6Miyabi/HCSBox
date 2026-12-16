// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace NanaBox::HostNatDhcp::LeaseEvidence
{
    constexpr bool ValidMac(std::string_view mac) noexcept
    {
        return mac.size()==12&&mac!="000000000000"&&
            mac.find_first_not_of("0123456789abcdef")==mac.npos&&
            std::string_view("02468ace").find(mac[1])!=std::string_view::npos;
    }
    constexpr bool ValidState(std::string_view state) noexcept
    {return state=="offer"||state=="bound"||state=="declined";}

    template<class Json>
    std::uint64_t Unsigned(Json const& raw,std::uint64_t maximum)
    {
        if(!raw.is_number_integer()||(!raw.is_number_unsigned()&&raw.template get<std::int64_t>()<0))
            throw std::invalid_argument("DHCP lease field must be an unsigned integer");
        auto value=raw.template get<std::uint64_t>();
        if(value>maximum)throw std::invalid_argument("DHCP lease field is out of range");
        return value;
    }

    struct StartupSummary
    {
        bool Restored = false;
        std::uint32_t Retained = 0, Expired = 0, Quarantined = 0;
        constexpr void Observe(bool expired,bool quarantined) noexcept
        {
            if(expired) ++Expired;
            else { ++Retained; if(quarantined) ++Quarantined; }
        }
    };

    constexpr bool ValidStartupRevision(std::string_view revision) noexcept
    {
        if(revision.size()!=36||revision=="00000000-0000-0000-0000-000000000000")return false;
        for(std::size_t i=0;i<revision.size();++i)
        {
            if(i==8||i==13||i==18||i==23)
            {
                if(revision[i]!='-')return false;
            }
            else if(std::string_view("0123456789abcdef").find(revision[i])==std::string_view::npos)return false;
        }
        return true;
    }

    template<class Json>
    std::optional<StartupSummary> ReadStartupReport(Json const& record)
    {
        try
        {
            if(record.at("State")!="DhcpRunning")return std::nullopt;
            auto const& startup=record.at("DhcpLeaseStartup");
            // WinNAT management writes Guid.ToString("D"); the DHCP owner
            // copies the exact text into the startup summary.
            auto const& current=record.at("Revision");
            auto const& reported=startup.at("Revision");
            auto const maxCount=(std::numeric_limits<std::uint32_t>::max)();
            if(!current.is_string()||!reported.is_string()||current!=reported||
                !ValidStartupRevision(current.template get_ref<std::string const&>())||
                !startup.at("Restored").is_boolean())return std::nullopt;
            auto const restored=startup.at("Restored").template get<bool>();
            auto const retained=Unsigned(startup.at("Retained"),maxCount);
            auto const expired=Unsigned(startup.at("Expired"),maxCount);
            auto const quarantined=Unsigned(startup.at("Quarantined"),maxCount);
            if(quarantined>retained||(!restored&&(retained||expired||quarantined)))return std::nullopt;
            return StartupSummary{restored,static_cast<std::uint32_t>(retained),
                static_cast<std::uint32_t>(expired),static_cast<std::uint32_t>(quarantined)};
        }
        catch(std::exception const&)
        {
            return std::nullopt;
        }
    }

    struct Row { std::uint32_t Address; std::string Mac; std::uint64_t Expires; std::string State; };
    template<class Json>
    Row Decode(Json const& source)
    {
        auto address=Unsigned(source.at("Address"),(std::numeric_limits<std::uint32_t>::max)());
        auto expires=Unsigned(source.at("Expires"),(std::numeric_limits<std::uint64_t>::max)());
        auto mac=source.at("Mac").template get<std::string>();
        auto state=source.at("State").template get<std::string>();
        if(!ValidMac(mac)||!ValidState(state))throw std::invalid_argument("DHCP lease identity or state is invalid");
        return {static_cast<std::uint32_t>(address),std::move(mac),expires,std::move(state)};
    }
}
