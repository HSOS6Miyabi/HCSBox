// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstddef>

namespace NanaBox::MirroredBindScope
{
    enum class Scope { Invalid, NoReservation, SharedPort };
    inline constexpr unsigned Tcp=6,Udp=17;
    struct Request
    {
        Scope Kind=Scope::Invalid;
        unsigned Protocol=0,Port=0;
    };

    constexpr Request Classify(std::array<unsigned char,20> const& bytes,bool mirroredLoopback) noexcept
    {
        auto zeros=[&](std::size_t first,std::size_t last)
        {
            for(auto index=first;index<last;++index)if(bytes[index])return false;
            return true;
        };
        if(zeros(0,bytes.size()))return {Scope::NoReservation,0,0};
        unsigned const protocol=bytes[0],family=bytes[1];
        unsigned const port=(static_cast<unsigned>(bytes[2])<<8)|bytes[3];
        if((protocol!=Tcp&&protocol!=Udp)||(family!=4&&family!=6)||!port)return {};
        if(family==4&&!zeros(8,bytes.size()))return {};
        bool const mapped=family==6&&zeros(4,14)&&bytes[14]==255&&bytes[15]==255;
        if(family==4||mapped)
        {
            auto const address=mapped?16u:4u;
            auto const first=bytes[address],second=bytes[address+1];
            if((first==127&&(!mirroredLoopback||second||bytes[address+2]||bytes[address+3]!=1))||
                first>=224||(first==169&&second==254))
                return {Scope::NoReservation,protocol,port};
        }
        else
        {
            auto const first=bytes[4],second=bytes[5];
            bool const loopback=bytes[19]==1&&zeros(4,19);
            bool const linkLocal=first==0xfe&&(second&0xc0u)==0x80;
            if(loopback||linkLocal||first==0xff)return {Scope::NoReservation,protocol,port};
        }
        // Native HCN owns the existing protocol/port key, not a claimed
        // family-specific lease. Do not mint a second reservation.
        return {Scope::SharedPort,protocol,port};
    }
}
