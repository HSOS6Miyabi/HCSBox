#pragma once

#include <Windows.h>
#include <utility>

namespace NanaBox
{
    inline thread_local bool SuppressMileXamlQuit = false;

    class ScopedMileXamlQuitPolicy
    {
        bool Previous;

    public:
        explicit ScopedMileXamlQuitPolicy(bool suppress) noexcept
            : Previous(std::exchange(SuppressMileXamlQuit, suppress)) {}
        ScopedMileXamlQuitPolicy(ScopedMileXamlQuitPolicy const&) = delete;
        ScopedMileXamlQuitPolicy& operator=(ScopedMileXamlQuitPolicy const&) = delete;
        ~ScopedMileXamlQuitPolicy() noexcept { SuppressMileXamlQuit = Previous; }
    };
}

inline void WINAPI NanaBoxMileXamlPostQuitMessage(int exitCode) noexcept
{
    if (exitCode != 0 || !NanaBox::SuppressMileXamlQuit)
        ::PostQuitMessage(exitCode);
}
