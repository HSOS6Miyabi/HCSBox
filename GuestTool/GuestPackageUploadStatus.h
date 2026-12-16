// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

namespace NanaBox
{
    // Match the existing Reap boundary without clearing or renewing a session.
    template<class Upload,class Time>
    constexpr bool GuestPackageUploadActive(Upload const* upload, Time now) noexcept
    {
        return upload && now < upload->Deadline;
    }
}
