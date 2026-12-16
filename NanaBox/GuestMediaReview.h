// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <string_view>

namespace NanaBox::GuestMediaReview
{
    enum class Operation { None, Mount, Eject };
    enum class InstallerRoute { Unknown, WindowsArm64Native, WindowsX64Native, WindowsX64Script, Linux };

    constexpr InstallerRoute RouteFromMedia(std::string_view platform, bool hasNativeLauncher) noexcept
    {
        if (platform=="windows-arm64")
            return hasNativeLauncher ? InstallerRoute::WindowsArm64Native : InstallerRoute::Unknown;
        if (platform=="windows-x64")
            return hasNativeLauncher ? InstallerRoute::WindowsX64Native : InstallerRoute::WindowsX64Script;
        if (platform=="linux-amd64" || platform=="linux-arm64") return InstallerRoute::Linux;
        return InstallerRoute::Unknown;
    }

    constexpr bool MayOfferContinuation(InstallerRoute route, Operation pending,
        bool sameRuntime, bool ownerRecord, bool exactStage) noexcept
    {
        return route!=InstallerRoute::Unknown && pending==Operation::None && sameRuntime && ownerRecord && exactStage;
    }

    // Cache evidence can establish an exact owner acknowledgment, never
    // native attachment or absence. Eject leaves no positive unique receipt.
    constexpr bool CanResolve(Operation pending, bool sameRuntime, bool ownerRecord,
        bool exactStageAcknowledged) noexcept
    {
        return pending == Operation::Mount && sameRuntime && ownerRecord && exactStageAcknowledged;
    }
}
