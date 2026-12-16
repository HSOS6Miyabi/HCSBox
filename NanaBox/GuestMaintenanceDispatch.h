// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox
{
    enum class GuestMaintenanceReceiptState { Unknown, Success, Failed };

    constexpr bool GuestMaintenanceReceiptIdValid(std::string_view id) noexcept
    {
        if (id.size() != 32) return false;
        for (auto c : id)
            if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f')) return false;
        return true;
    }

    constexpr GuestMaintenanceReceiptState MatchGuestMaintenanceReceipt(
        std::string_view expected, std::string_view expectedOperation,
        std::string_view found, std::string_view operation,
        std::string_view result) noexcept
    {
        if (!GuestMaintenanceReceiptIdValid(expected) || found != expected ||
            (expectedOperation != "Upgrade" && expectedOperation != "Uninstall") ||
            operation != expectedOperation) return GuestMaintenanceReceiptState::Unknown;
        if (result == "Success") return GuestMaintenanceReceiptState::Success;
        if (result == "Failed") return GuestMaintenanceReceiptState::Failed;
        return GuestMaintenanceReceiptState::Unknown;
    }

    // The mutation can replace its own connection. Never retry it here.
    // A negative or missing response is not proof that the guest did not act.
    template<typename Dispatch, typename IsOriginalInstance>
    bool GuestMaintenanceAccepted(Dispatch dispatch, IsOriginalInstance isOriginalInstance) noexcept
    {
        try
        {
            return dispatch() && isOriginalInstance();
        }
        catch (...)
        {
            return false;
        }
    }
}
