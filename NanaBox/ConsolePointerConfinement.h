// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <optional>

namespace NanaBox::ConsolePointer
{
    struct ScreenRect
    {
        long Left, Top, Right, Bottom;
        constexpr bool operator==(ScreenRect const&) const noexcept = default;
    };

    // Win32 device pixels, with exclusive right and bottom edges.
    constexpr std::optional<ScreenRect> VisibleClip(ScreenRect Image, ScreenRect Viewport, ScreenRect Desktop) noexcept
    {
        ScreenRect Clip{
            (std::max)({Image.Left, Viewport.Left, Desktop.Left}),
            (std::max)({Image.Top, Viewport.Top, Desktop.Top}),
            (std::min)({Image.Right, Viewport.Right, Desktop.Right}),
            (std::min)({Image.Bottom, Viewport.Bottom, Desktop.Bottom})};
        if (Clip.Left >= Clip.Right || Clip.Top >= Clip.Bottom) return {};
        return Clip;
    }

    // ClipCursor is desktop-wide and exposes no owner handle. Keep the last
    // rectangle we successfully applied; don't move or release a newer clip
    // that has a different rectangle.
    class ClipLease
    {
        std::optional<ScreenRect> Applied;
    public:
        bool Active() const noexcept { return Applied.has_value(); }
        bool Matches(std::optional<ScreenRect> Actual) const noexcept { return Applied && Applied == Actual; }
        void Record(ScreenRect Clip) noexcept { Applied = Clip; }

        void Forget() noexcept { Applied.reset(); }

        template<class Release>
        bool ReleaseIfOwned(std::optional<ScreenRect> Actual, Release ReleaseSystemClip) noexcept
        {
            if (!Applied || !Actual) return false;
            if (!Matches(Actual))
            {
                Forget();
                return false;
            }
            // Leave the lease available for a later attempt if Win32 refused.
            if (!ReleaseSystemClip()) return false;
            Forget();
            return true;
        }
    };
}
