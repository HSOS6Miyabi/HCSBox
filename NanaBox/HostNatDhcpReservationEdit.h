// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostNatDhcpSettings.h"
#include "HostDhcpLeaseEvidence.h"
#include <string_view>
#include <optional>

namespace NanaBox::HostNatDhcp::ReservationEdit
{
    struct Selection
    {
        std::string ScopeId,Revision,Mac,Address;
    };

    inline std::string CanonicalMac(std::string_view value)
    {
        std::string mac;
        for(char c:value)
        {
            if(c==':'||c=='-'||c==' ')continue;
            if(c>='A'&&c<='F')c=static_cast<char>(c-'A'+'a');
            mac.push_back(c);
        }
        if(!LeaseEvidence::ValidMac(mac))throw std::invalid_argument("Set a static unicast MAC");
        return mac;
    }

    inline Json const& ExactRecord(Json const& records,std::string_view id)
    {
        if(id.empty()||!records.is_array())throw std::invalid_argument("Select an exact managed switch");
        Json const* result=nullptr;
        Json const exactId=std::string(id);
        for(auto const& record:records)if(record.at("Id")==exactId)
        {
            if(result)throw std::invalid_argument("Managed switch identity is ambiguous");
            result=&record;
        }
        if(!result)throw std::invalid_argument("Refresh switch choices");
        return *result;
    }

    inline Selection Capture(Json const& records,std::string_view scopeId,std::string_view mac)
    {
        auto const& record=ExactRecord(records,scopeId);
        Selection result{std::string(scopeId),record.at("Revision").get<std::string>(),CanonicalMac(mac),{}};
        if(!LeaseEvidence::ValidStartupRevision(result.Revision))throw std::invalid_argument("Invalid switch revision");
        auto const& settings=record.at("Settings");
        (void)Settings::Parse(settings);
        for(auto const& row:settings.value("Reservations",Json::array()))
            if(CanonicalMac(row.at("Mac").get<std::string>())==result.Mac)
                result.Address=row.at("Address").get<std::string>();
        return result;
    }

    // Compare the original reviewed identity, not merely the most recently
    // refreshed catalog revision. The existing backend still checks CAS.
    inline Json BuildUpdate(std::optional<Selection> const& loaded,Json const& records,
        std::string_view scopeId,std::string_view mac,std::string const& desiredAddress)
    {
        if(!loaded)throw std::invalid_argument("Read this reservation before saving");
        auto const& original=*loaded;
        auto const current=Capture(records,scopeId,mac);
        if(current.ScopeId!=original.ScopeId||current.Revision!=original.Revision||
            current.Mac!=original.Mac||current.Address!=original.Address)
            throw std::invalid_argument("The reservation context changed; select the switch again");
        auto settings=ExactRecord(records,scopeId).at("Settings");
        auto reservations=Json::array();
        for(auto const& row:settings.value("Reservations",Json::array()))
            if(CanonicalMac(row.at("Mac").get<std::string>())!=original.Mac)reservations.push_back(row);
        if(!desiredAddress.empty())reservations.push_back(Json{{"Mac",original.Mac},{"Address",desiredAddress}});
        settings["Reservations"]=std::move(reservations);
        (void)Settings::Parse(settings);
        return {{"Id",original.ScopeId},{"ExpectedRevision",original.Revision},{"Settings",std::move(settings)}};
    }
}
