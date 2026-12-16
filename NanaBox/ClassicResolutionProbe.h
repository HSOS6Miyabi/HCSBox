// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>

namespace NanaBox
{
    struct ConsolePixelSize
    {
        long Width, Height;
    };

    constexpr bool ValidConsoleFramebuffer(long Width, long Height) noexcept
    {
        return Width > 0 && Height > 0 && Width <= 32768 && Height <= 32768;
    }

    constexpr ConsolePixelSize FirstClassicFramebuffer(long Width, long Height) noexcept
    {
        // Configured geometry is a presentation fallback, never readback.
        return ValidConsoleFramebuffer(Width, Height) ? ConsolePixelSize{Width, Height} : ConsolePixelSize{1024, 768};
    }

    constexpr unsigned EffectiveConsoleZoom(unsigned Preferred, bool CanEnlarge) noexcept
    {
        return CanEnlarge ? Preferred : (std::min)(Preferred, 100u);
    }

    constexpr ConsolePixelSize FitClassicFramebuffer(ConsolePixelSize Guest, ConsolePixelSize View, bool CanEnlarge) noexcept
    {
        if (View.Width <= 0 || View.Height <= 0) return {1, 1};
        Guest = FirstClassicFramebuffer(Guest.Width, Guest.Height);
        if (!CanEnlarge && Guest.Width <= View.Width && Guest.Height <= View.Height) return Guest;
        // Rectangles are physical Win32 pixels. Use integer ratios so that a
        // limiting dimension stays inside the viewport even on high-DPI displays.
        auto WidthLimited = static_cast<std::int64_t>(View.Width) * Guest.Height;
        auto HeightLimited = static_cast<std::int64_t>(View.Height) * Guest.Width;
        if (WidthLimited <= HeightLimited)
            return {View.Width, (std::max)(1L, static_cast<long>(WidthLimited / Guest.Width))};
        return {(std::max)(1L, static_cast<long>(HeightLimited / Guest.Height)), View.Height};
    }

    // A transport connect or a successful API call is not display readback.
    // Until this connection reports a framebuffer, do not request a resize.
    class ClassicResolutionProbe
    {
    public:
        enum class State { Unknown, Pending, Confirmed, Unavailable };

        State Status() const noexcept { return m_State; }
        bool NeedsTick() const noexcept { return m_Allowed || m_State == State::Pending; }
        bool RetryRequired() const noexcept { return m_RetryRequired; }

        void RestoreRetryRequired(bool Required) noexcept
        {
            m_RetryRequired = Required;
            ResetConnection();
        }

        void ResetConnection() noexcept
        {
            ClearAttempt();
            m_LoggedIn = m_Observed = false;
        }

        bool SetResizeAllowed(bool Allowed) noexcept
        {
            if (Allowed == m_ResizeAllowed) return false;
            m_ResizeAllowed = Allowed;
            ClearAttempt();
            return true;
        }

        void Login(std::uint64_t Now) noexcept
        {
            if (m_LoggedIn) return;
            m_LoggedIn = true;
            // A saved mode chooses the presentation, not consent to mutate a
            // new guest session. A fresh selection/Retry arms this connection.
            m_ReadyAt = Now + 200;
        }

        // Selecting the mode or clicking Retry opts in to exactly one new
        // attempt. Do not clear a remembered failure until the guest confirms.
        bool Select(bool Automatic, std::uint64_t Now) noexcept
        {
            if (Automatic && (!m_ResizeAllowed || m_State == State::Pending)) return false;
            m_State = State::Unknown;
            m_Allowed = Automatic;
            m_ReadyAt = Now + 200;
            m_Deadline = 0;
            return true;
        }

        bool Begin(long Width, long Height, std::uint64_t Now) noexcept
        {
            if (!m_ResizeAllowed || !m_LoggedIn || !m_Observed || !m_Allowed || Now < m_ReadyAt ||
                Width < 200 || Height < 200 || Width > 8192 || Height > 8192)
                return false;
            m_TargetWidth = Width;
            m_TargetHeight = Height;
            m_State = State::Pending;
            m_Allowed = false;
            m_Deadline = Now + 3000;
            return true;
        }

        bool Observe(long Width, long Height, std::uint64_t Now) noexcept
        {
            if (!ValidConsoleFramebuffer(Width, Height)) return false;
            m_Observed = true;
            if (m_State != State::Pending || Now >= m_Deadline ||
                Width != m_TargetWidth || Height != m_TargetHeight) return false;
            m_State = State::Confirmed;
            m_RetryRequired = false;
            m_Allowed = true;
            m_ReadyAt = Now + 200;
            return true;
        }

        bool Poll(std::uint64_t Now) noexcept
        {
            return m_State == State::Pending && Now >= m_Deadline && Fail();
        }

        bool Fail() noexcept
        {
            if (m_State != State::Pending) return false;
            m_State = State::Unavailable;
            m_RetryRequired = true;
            m_Allowed = false;
            return true;
        }

    private:
        void ClearAttempt() noexcept
        {
            m_State = m_RetryRequired ? State::Unavailable : State::Unknown;
            m_Allowed = false;
            m_ReadyAt = m_Deadline = 0;
        }

        State m_State = State::Unknown;
        bool m_ResizeAllowed = false;
        bool m_RetryRequired = false;
        bool m_LoggedIn = false;
        bool m_Observed = false;
        bool m_Allowed = false;
        std::uint64_t m_ReadyAt = 0;
        std::uint64_t m_Deadline = 0;
        long m_TargetWidth = 0;
        long m_TargetHeight = 0;
    };
}
