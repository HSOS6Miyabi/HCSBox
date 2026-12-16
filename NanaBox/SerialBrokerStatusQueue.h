// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace NanaBox::SerialBrokerStatusQueue
{
    inline constexpr std::size_t Limit=4096;

    // Endpoint::sending owns the current overlapped write separately. Never
    // overwrite an unsent transition. If the bounded queue fills, the caller
    // retires this status connection instead of presenting an incomplete cycle.
    inline bool Enqueue(std::string& last,std::string& queued,std::string_view state,
        std::size_t limit=Limit)
    {
        if(state.empty()||last==state)return true;
        if(queued.size()>limit||state.size()>limit-queued.size())return false;
        queued.append(state);
        last.assign(state);
        return true;
    }
}
