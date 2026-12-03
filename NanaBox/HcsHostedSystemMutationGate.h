// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsHostedSystemSelection.h"
namespace NanaBox::HostedSystems
{
class MutationGate
{
    winrt::handle Mutex;
    bool Held=false;
public:
    explicit MutationGate(std::string const& managedId)
    {
        auto canonical=CanonicalNativeCheckpointId(managedId);
        Mutex.attach(::CreateMutexW(nullptr,FALSE,winrt::to_hstring("Global\\NanaBox.HostedParent."+canonical).c_str()));
        winrt::check_pointer(Mutex.get());auto wait=::WaitForSingleObject(Mutex.get(),0);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        Held=true;
    }
    ~MutationGate(){if(Held)::ReleaseMutex(Mutex.get());}
    MutationGate(MutationGate const&)=delete;MutationGate& operator=(MutationGate const&)=delete;
};
}
