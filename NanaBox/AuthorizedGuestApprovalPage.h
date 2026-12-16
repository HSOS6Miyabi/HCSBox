// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox
{
    struct AuthorizedGuestApprovalRow
    {
        std::string Alias;
        bool ApprovedReadOnly;
    };

    struct AuthorizedGuestApprovalPage
    {
        std::vector<AuthorizedGuestApprovalRow> Rows;
        std::size_t Offset, NextOffset, Total;
        bool HasNext() const noexcept {return NextOffset<Total;}
    };

    // Present only the already authenticated list. The host policy mode
    // describes approval, not mount state or effective guest ACL permissions.
    template<class Json> AuthorizedGuestApprovalPage ReadAuthorizedGuestApprovalPage(Json const& items,std::size_t offset)
    {
        constexpr std::size_t pageSize=12;
        if(!items.is_array()||items.size()>4096||offset%pageSize!=0||
            (items.empty()?offset!=0:offset>=items.size()))
            throw std::invalid_argument("Invalid authorized guest list page");
        auto const end=offset+(std::min)(pageSize,items.size()-offset);
        AuthorizedGuestApprovalPage result{{},offset,end,items.size()};
        for(auto i=offset;i<end;++i)
        {
            auto const& row=items.at(i);
            auto const& mode=row.at("ReadOnly");
            if(!mode.is_boolean())throw std::invalid_argument("Invalid guest file approval mode");
            result.Rows.push_back({row.at("Alias").template get<std::string>(),mode==true});
        }
        return result;
    }
}
