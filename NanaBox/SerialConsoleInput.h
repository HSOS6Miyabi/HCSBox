// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace NanaBox
{
    enum class SerialInputBatchResult { Accepted, Detach, Rejected };

    // Treat detach as an instruction about the whole batch, not as a
    // character to encounter after processing earlier keys in the batch.
    template <typename Record, typename IsDetach, typename Visit>
    SerialInputBatchResult VisitSerialInputBatch(Record const* records, std::size_t count,
        IsDetach isDetach, Visit visit)
    {
        for (std::size_t i = 0; i < count; ++i)
            if (isDetach(records[i])) return SerialInputBatchResult::Detach;
        for (std::size_t i = 0; i < count; ++i)
            if (!visit(records[i])) return SerialInputBatchResult::Rejected;
        return SerialInputBatchResult::Accepted;
    }

    class SerialConsoleInput
    {
        char16_t High=0;
        unsigned HighRepeats=0;

    public:
        enum class Navigation { Up, Down, Right, Left, Home, End, Insert, Delete, PageUp, PageDown };

        bool AppendNavigation(Navigation key,unsigned repeats,std::string& queue,std::size_t limit)
        {
            if (!repeats) return true;
            std::string_view bytes;
            switch (key)
            {
            case Navigation::Up: bytes="\x1b[A"; break;
            case Navigation::Down: bytes="\x1b[B"; break;
            case Navigation::Right: bytes="\x1b[C"; break;
            case Navigation::Left: bytes="\x1b[D"; break;
            case Navigation::Home: bytes="\x1b[H"; break;
            case Navigation::End: bytes="\x1b[F"; break;
            case Navigation::Insert: bytes="\x1b[2~"; break;
            case Navigation::Delete: bytes="\x1b[3~"; break;
            case Navigation::PageUp: bytes="\x1b[5~"; break;
            case Navigation::PageDown: bytes="\x1b[6~"; break;
            default: return true;
            }
            Reset();
            if(queue.size()>limit || repeats>(limit-queue.size())/bytes.size()) return false;
            for(unsigned i=0;i<repeats;++i) queue.append(bytes);
            return true;
        }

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
