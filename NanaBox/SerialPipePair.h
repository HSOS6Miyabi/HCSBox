// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <utility>

namespace NanaBox::SerialPipePair
{
    struct Result
    {
        std::uint32_t Error;
        bool DifferentOwners;
        bool Connected() const noexcept { return !Error && !DifferentOwners; }
    };

    // Publish only a complete pair. A contended status pipe must never make
    // this client hold an idle data slot until its next retry.
    template<class Handle, class Open, class Owner>
    Result AttachOnce(Handle& data, Handle& status, Open open, Owner owner)
    {
        Handle nextData, nextStatus;
        if (auto error = open(false, nextData)) return {error, false};
        if (auto error = open(true, nextStatus)) return {error, false};
        std::uint32_t dataPid = 0, statusPid = 0;
        if (auto error = owner(nextData, dataPid)) return {error, false};
        if (auto error = owner(nextStatus, statusPid)) return {error, false};
        if (!dataPid || dataPid != statusPid) return {0, true};
        data = std::move(nextData);
        status = std::move(nextStatus);
        return {0, false};
    }

    constexpr unsigned WaitMilliseconds(std::uint64_t now, std::uint64_t deadline, unsigned interval) noexcept
    {
        if (now >= deadline) return 0;
        const auto remaining = deadline - now;
        return remaining < interval ? static_cast<unsigned>(remaining) : interval;
    }
}
