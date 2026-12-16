// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <string>

namespace NanaBox::ManagedColdStartRecovery
{
    enum class Stage { Prepared, Invoking, Rejected, Spawned };
    enum class Resolution { Preserve, Stopped, Reconnecting };
    struct Witness
    {
        Stage Phase = Stage::Prepared;
        std::string Ticket, Ready;
        std::uint64_t Sequence = 0, Pid = 0, Creation = 0;
    };

    inline bool DefinitelyNotSpawned(Stage stage) noexcept
    {
        return stage == Stage::Prepared || stage == Stage::Rejected;
    }

    inline bool SameOperation(Witness const& expected, Witness const& current) noexcept
    {
        return !expected.Ticket.empty() && expected.Ticket == current.Ticket &&
            expected.Sequence == current.Sequence && expected.Ready == current.Ready;
    }

    inline bool SameUnspawnedEvidence(Witness const& expected, Witness const& current) noexcept
    {
        return DefinitelyNotSpawned(expected.Phase) && current.Phase == expected.Phase &&
            !expected.Pid && !expected.Creation && !current.Pid && !current.Creation &&
            SameOperation(expected, current);
    }

    inline Resolution ResolveFailure(Witness const& exact, Witness const& current) noexcept
    {
        if (!SameOperation(exact, current)) return Resolution::Preserve;
        return DefinitelyNotSpawned(exact.Phase) ? Resolution::Stopped : Resolution::Reconnecting;
    }

    // A fresh kernel-authenticated PID/creation time is required even when a
    // crash left only the exact prepublished readiness identity in the ledger.
    inline bool MatchesOwner(Witness const& expected, Witness const& observed) noexcept
    {
        return !DefinitelyNotSpawned(expected.Phase) && !expected.Ready.empty() &&
            SameOperation(expected, observed) && observed.Pid && observed.Creation &&
            (!expected.Pid || expected.Pid == observed.Pid) &&
            (!expected.Creation || expected.Creation == observed.Creation);
    }
}
