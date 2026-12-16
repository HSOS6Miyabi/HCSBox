// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace NanaBox::HcnInventoryRowEvidence
{
    constexpr char const* Failure(std::string_view kind,std::uint32_t code,bool propertyLookup) noexcept
    {
        // Microsoft HCN HRESULTs: distinguish only the exact public error
        // for this requested object kind, not missing layers/references.
        return propertyLookup&&((kind=="Network"&&code==0x803b0001u)||(kind=="Endpoint"&&code==0x803b0002u))?
            "NotFoundAtRead":"Unverified";
    }

    constexpr bool Selectable(bool hasError,bool hasStatus,bool statusVerified,bool identityPresent) noexcept
    {
        return identityPresent&&!hasError&&(!hasStatus||statusVerified);
    }

    template<class Json>
    bool Selectable(Json const& row)
    {
        if(!row.is_object())return false;
        bool identity=row.contains("Id")&&row.at("Id").is_string()&&
            !row.at("Id").template get_ref<std::string const&>().empty()&&row.contains("Name")&&row.at("Name").is_string();
        bool hasStatus=row.contains("InventoryState");
        return Selectable(row.contains("Error"),hasStatus,hasStatus&&row.at("InventoryState")=="Verified",identity);
    }
}
