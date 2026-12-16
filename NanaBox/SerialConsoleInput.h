// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace NanaBox
{
    class SerialConsoleInput
    {
        char16_t High=0;
        unsigned HighRepeats=0;

    public:
        void Reset() noexcept {High=0;HighRepeats=0;}

        // Windows console records carry UTF-16 code units. Do not synthesize
        // replacement characters into the guest's byte stream. A malformed
        // half is discarded without losing the next valid key.
        bool Append(char16_t unit,unsigned repeats,std::string& queue,std::size_t limit)
        {
            if(!unit||!repeats)return true;
            if(unit>=0xd800&&unit<=0xdbff)
            {
                High=unit;HighRepeats=repeats;
                return true;
            }
            std::uint32_t scalar=unit;
            if(unit>=0xdc00&&unit<=0xdfff)
            {
                if(!High)return true;
                scalar=0x10000u+((static_cast<std::uint32_t>(High)-0xd800u)<<10)+(unit-0xdc00u);
                // Emit only complete pairs when repeat counts differ.
                if(HighRepeats<repeats)repeats=HighRepeats;
            }
            Reset();
            char bytes[4]{};
            unsigned length=scalar<=0x7f?1:scalar<=0x7ff?2:scalar<=0xffff?3:4;
            if(queue.size()>limit||repeats>(limit-queue.size())/length)return false;
            if(length==1)bytes[0]=static_cast<char>(scalar);
            else
            {
                for(unsigned i=length-1;i>0;--i)
                {
                    bytes[i]=static_cast<char>(0x80u|(scalar&0x3fu));
                    scalar>>=6;
                }
                bytes[0]=static_cast<char>((length==2?0xc0u:length==3?0xe0u:0xf0u)|scalar);
            }
            for(unsigned i=0;i<repeats;++i)queue.append(bytes,length);
            return true;
        }
    };
}
