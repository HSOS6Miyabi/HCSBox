// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
namespace NanaBox::HcnPortReservation
{
    enum class Outcome { Owned, Conflict, Unavailable };
    inline constexpr std::uint32_t PortAlreadyExists=0x803b0013u; // HCN_E_PORT_ALREADY_EXISTS
    inline constexpr std::uint32_t AddressInUse=0x80072740u; // HRESULT_FROM_WIN32(WSAEADDRINUSE)
    inline constexpr std::uint32_t Unexpected=0x8000ffffu; // E_UNEXPECTED
    inline std::uint32_t FailureStatus(std::uint32_t status) noexcept
    { return (status&0x80000000u)!=0?status:Unexpected; }

    template<class Handle>
    struct NativeResult
    { Outcome State; std::uint32_t Status; Handle Value; bool OwnershipUnverified=false; };

    // A failed or otherwise contradictory call does not establish ownership
    // of the opaque out-value. Never cache or release those values.
    template<class Handle,class Allocate,class Valid>
    NativeResult<Handle> Acquire(Allocate allocate,Valid valid)
    {
        Handle handle{};
        auto status=static_cast<std::uint32_t>(allocate(&handle));
        if(status==0&&valid(handle))return {Outcome::Owned,0,handle};
        if(handle!=Handle{} || (status&0x80000000u)==0)
            return {Outcome::Unavailable,FailureStatus(status),{},true};
        if(status==PortAlreadyExists||status==AddressInUse)return {Outcome::Conflict,status,{}};
        return {Outcome::Unavailable,FailureStatus(status),{}};
    }
}
