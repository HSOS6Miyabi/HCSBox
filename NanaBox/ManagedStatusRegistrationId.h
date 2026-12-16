// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <string>
#include <string_view>

namespace NanaBox
{
    // Prompt-only validation; the existing RPC client independently validates
    // all requests and the broker still authenticates and authorizes the ID.
    inline std::wstring ManagedStatusRegistrationId(std::wstring_view value)
    {
        if(value.size()>=80)return {};
        auto const first=value.find_first_not_of(L" \t\r\n");
        if(first==value.npos)return {};
        value=value.substr(first,value.find_last_not_of(L" \t\r\n")-first+1);
        if(value.size()==38&&value.front()==L'{'&&value.back()==L'}')
            value=value.substr(1,36);
        if(value.size()!=36)return {};
        bool nonzero=false;
        for(std::size_t i=0;i<value.size();++i)
        {
            auto const ch=value[i];
            if(i==8||i==13||i==18||i==23)
            {
                if(ch!=L'-')return {};
            }
            else
            {
                if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'a'&&ch<=L'f')||(ch>=L'A'&&ch<=L'F')))return {};
                nonzero=nonzero||ch!=L'0';
            }
        }
        if(!nonzero)return {};
        return L"{"+std::wstring(value)+L"}";
    }
}
