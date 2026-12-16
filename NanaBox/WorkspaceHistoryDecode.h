// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NanaBox::WorkspaceHistory
{
    template<class SamePath>
    std::vector<std::wstring> DecodePaths(std::wstring_view value,std::size_t maximum,SamePath same)
    {
        if(value.size()<2 || value.back()!=L'\0' || value[value.size()-2]!=L'\0')return {};
        std::vector<std::wstring> paths;
        while(!value.empty())
        {
            auto end=value.find(L'\0');
            if(end==std::wstring_view::npos)return {};
            if(!end)
            {
                if(value.find_first_not_of(L'\0')!=std::wstring_view::npos)return {};
                return paths;
            }
            std::wstring candidate(value.substr(0,end));
            if(paths.size()<maximum && candidate.size()<32767 &&
                std::none_of(paths.begin(),paths.end(),[&](auto const& entry){return same(entry,candidate);}))
                paths.push_back(std::move(candidate));
            value.remove_prefix(end+1);
        }
        return {};
    }
}
