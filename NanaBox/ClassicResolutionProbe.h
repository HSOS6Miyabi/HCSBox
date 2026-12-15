// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace NanaBox
{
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
            m_State = m_RetryRequired ? State::Unavailable : State::Unknown;
            m_LoggedIn = m_Observed = m_Allowed = false;
            m_ReadyAt = m_Deadline = 0;
        }

        void Login(bool Automatic, std::uint64_t Now) noexcept
        {
            if (m_LoggedIn) return;
            m_LoggedIn = true;
            m_Allowed = Automatic && !m_RetryRequired;
            m_ReadyAt = Now + 200;
        }

        // Selecting the mode or clicking Retry opts in to exactly one new
        // attempt. Do not clear a remembered failure until the guest confirms.
        bool Select(bool Automatic, std::uint64_t Now) noexcept
        {
            if (Automatic && m_State == State::Pending) return false;
            m_State = State::Unknown;
            m_Allowed = Automatic && m_LoggedIn;
            m_ReadyAt = Now + 200;
            m_Deadline = 0;
            return true;
        }

        bool Begin(long Width, long Height, std::uint64_t Now) noexcept
        {
            if (!m_LoggedIn || !m_Observed || !m_Allowed || Now < m_ReadyAt ||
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
            if (Width <= 0 || Height <= 0 || Width > 32768 || Height > 32768)
                return false;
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
        State m_State = State::Unknown;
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
