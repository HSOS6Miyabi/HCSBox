// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceApi.h"
#include "NativeColdStartAdmission.h"
#include "RuntimeControl.h"

namespace NanaBox
{
// Acquire VM ownership before the artifact-store policy lock. Keep the exact
// namespace throughout the absence proof; a missing export is never absence.
class HcsStoppedOwnership
{
    winrt::handle Mutex;
    bool Held = false;
    std::string Namespace, Kernel;

  public:
    HcsStoppedOwnership(HcsNamespaceIdentity const &identity, std::string const &friendlyName)
        : Namespace(identity.NamespaceId), Kernel(identity.KernelName(friendlyName))
    {
        Mutex.attach(::CreateMutexW(nullptr, FALSE, RuntimeVmMutexName(Kernel).c_str()));
        winrt::check_bool(bool(Mutex));
        auto wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (wait == WAIT_TIMEOUT)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Another runtime owns this HCS identity.");
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
            winrt::throw_last_error();
        Held = true;
        try
        {
            VerifyAbsent();
        }
        catch (...)
        {
            ::ReleaseMutex(Mutex.get());
            Held = false;
            throw;
        }
    }
    void VerifyAbsent() const
    {
        if(!Held)throw winrt::hresult_illegal_method_call();
        HCS_SYSTEM system=nullptr;
        auto status=HcsNamespaceApi::Instance().Open(Namespace,Kernel,&system);
        auto present=system!=nullptr;
        if(present)::HcsCloseComputeSystem(system);
        if(NativeColdStartAbsent(status,static_cast<HRESULT>(HCS_E_SYSTEM_NOT_FOUND),present))return;
        if(SUCCEEDED(status))
            throw winrt::hresult_illegal_method_call(L"Stop and release this HCS identity before changing storage.");
        if(present)throw winrt::hresult_error(E_UNEXPECTED,L"Conflicting HCS source absence evidence.");
        winrt::check_hresult(status);
    }

    template <class Configuration>
    explicit HcsStoppedOwnership(Configuration const &configuration)
        : HcsStoppedOwnership(configuration.HcsIdentity, configuration.Name)
    {
    }
    HcsStoppedOwnership(HcsStoppedOwnership const &) = delete;
    HcsStoppedOwnership &operator=(HcsStoppedOwnership const &) = delete;
    ~HcsStoppedOwnership()
    {
        if (Held)
            ::ReleaseMutex(Mutex.get());
    }
};
} // namespace NanaBox
