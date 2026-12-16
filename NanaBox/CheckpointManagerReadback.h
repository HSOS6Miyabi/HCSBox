// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    enum class CheckpointManagerOutcome { NotSent, Unconfirmed, ReportedFailure, ReportedSuccess };

    class CheckpointManagerReadback
    {
        bool Current=false;

    public:
        bool Fresh() const noexcept { return Current; }
        void Invalidate() noexcept { Current=false; }
        void RecordFresh() noexcept { Current=true; }

        bool Allows(bool refresh, bool busy, bool admitted) const noexcept
        {
            return !busy&&(refresh||(Current&&admitted));
        }
    };
}
