// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <winrt/base.h>

namespace NanaBox
{
    struct GuestCacheReclaimSnapshot
    {
        std::string Mode;
        std::string State;
        std::uint64_t IdleSeconds{};
        std::uint64_t ReclaimCount{};
        std::uint32_t LastErrorCode{};
    };

    inline std::optional<GuestCacheReclaimSnapshot> ParseGuestCacheReclaimReply(
        nlohmann::json const& reply, std::string const& nonce, bool enabling) noexcept
    {
        try
        {
            if (!reply.is_object() || reply.size() != 6 || reply.at("Nonce") != nonce) return {};
            auto mode = reply.at("Mode").get<std::string>();
            auto state = reply.at("State").get<std::string>();
            if ((mode != "Disabled" && mode != "DropCache") || (!enabling && mode != "Disabled")) return {};
            if (state != "Disabled" && state != "WaitingForIdle" && state != "LeaseExpired" &&
                state != "GuestConsentRequired" && state != "Unsupported" && state != "Error" && state != "IdleReclaimed") return {};
            auto number = [](nlohmann::json const& value) -> std::uint64_t
            {
                if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
                    throw std::invalid_argument("Invalid cache reclaim counter");
                return value.get<std::uint64_t>();
            };
            auto idle = number(reply.at("IdleSeconds"));
            auto count = number(reply.at("ReclaimCount"));
            auto error = number(reply.at("LastErrorCode"));
            if (idle > 120 || error > (std::numeric_limits<std::int32_t>::max)()) return {};
            return GuestCacheReclaimSnapshot{std::move(mode), std::move(state), idle, count, static_cast<std::uint32_t>(error)};
        }
        catch (...) { return {}; }
    }

    std::optional<GuestCacheReclaimSnapshot> RenewGuestCacheReclaim(winrt::guid const& runtimeId,
        bool enable, std::atomic<bool> const& stop) noexcept;
}
