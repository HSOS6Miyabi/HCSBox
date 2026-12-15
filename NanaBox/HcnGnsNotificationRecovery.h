// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace NanaBox
{
    // Serial owner-worker state. No callback may mutate it. A successful
    // rebind retires the old transport, but not the need for a full resync.
    class HcnGnsNotificationRecovery
    {
    public:
        enum Reason : std::uint32_t
        {
            Overflow=1u, DrainFailure=2u, WrongEpoch=4u, NotificationFailure=8u,
            Disconnect=16u, MissingTransport=32u
        };

        void Note(Reason reason) noexcept
        {
            Reasons |= reason;
            RebindPending = true;
        }
        void Rebound() noexcept { RebindPending = false; }
        bool RebindRequired() const noexcept { return RebindPending; }
        bool Pending() const noexcept { return Reasons != 0; }
        bool Has(Reason reason) const noexcept { return (Reasons & reason) != 0; }
        std::uint32_t ReasonMask() const noexcept { return Reasons; }

        bool ConfirmFullSync() noexcept
        {
            if (RebindPending) return false;
            Reasons = 0;
            return true;
        }
    private:
        std::uint32_t Reasons = 0;
        bool RebindPending = false;
    };
}
