// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string>
#include <string_view>

namespace NanaBox::SerialConsoleStatusOrder
{
    class Status
    {
        std::string Line;
        bool Connected=false;
    public:
        bool CanSend(bool statusReady) const noexcept {return Connected&&!statusReady;}

        template<class Reset,class Complete,class Error>
        Error Feed(std::string_view bytes,Reset reset,Complete complete,Error invalid)
        {
            for(char byte:bytes)
            {
                if(Line.empty())
                {
                    Connected=false;
                    reset();
                }
                if(byte!='\n')
                {
                    if(Line.size()>=32)return invalid;
                    Line+=byte;
                    continue;
                }
                if(Line!="connected"&&Line!="paused"&&Line!="busy"&&Line!="missing"&&Line!="denied"&&Line!="waiting")
                    return invalid;
                auto result=complete(Line);
                if(result!=Error{})return result;
                Connected=Line=="connected";
                Line.clear();
            }
            return Error{};
        }
    };
}
