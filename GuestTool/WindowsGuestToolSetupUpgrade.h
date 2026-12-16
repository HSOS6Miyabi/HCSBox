// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>
#include <exception>

namespace NanaBox::GuestToolSetup
{
    struct FileIdentity {std::uint32_t Volume,IndexHigh,IndexLow;};

    constexpr bool SameFileIdentity(FileIdentity left,FileIdentity right) noexcept
    {
        return left.Volume==right.Volume&&left.IndexHigh==right.IndexHigh&&left.IndexLow==right.IndexLow;
    }

    // A stop request is not proof. If the service is still running or its
    // state is unavailable, retain its registration and installed payload.
    template<class RequestStop,class Stopped,class Remove>
    bool RemoveCreatedServiceAfterStop(RequestStop requestStop,Stopped stopped,Remove remove)
    {
        requestStop();
        return stopped()&&remove();
    }

    // Slot order: network then core, and binary then uninstaller. The caller
    // stages and backs up both files before entering, under its setup lock.
    template<class Stop, class Replace, class Restore, class Start, class RollbackFailure>
    void UpgradeOwnedPair(std::array<bool,2> const& running, Stop stop,
        Replace replace, Restore restore, Start start, RollbackFailure rollbackFailure)
    {
        bool replacing=false;
        try
        {
            for(unsigned i=0;i<2;++i)if(running[i])stop(i);
            replacing=true;
            for(unsigned i=0;i<2;++i)replace(i);
            for(unsigned i=0;i<2;++i)if(running[i])start(i);
        }
        catch(...)
        {
            auto const original=std::current_exception();
            try
            {
                if(replacing)
                {
                    for(unsigned i=0;i<2;++i)stop(i);
                    for(unsigned i=0;i<2;++i)restore(i);
                }
                for(unsigned i=0;i<2;++i)if(running[i])start(i);
            }
            catch(...)
            {
                rollbackFailure();
                throw;
            }
            std::rethrow_exception(original);
        }
    }
}
