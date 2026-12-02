// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computecore.h>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <cstdint>

namespace NanaBox::HcsWorkflows
{
    // A lifecycle hint subscription for one exact HCS_PROCESS owned by one
    // runtime session. No PID lookup and no manager/stream pointer crosses into
    // an HCS callback. WaitForProcessExit remains the authoritative exit check.
    class ProcessCallback
    {
        struct State { std::atomic<bool> ExitHint{false},Disconnected{false}; };
        struct Registry
        {
            std::mutex Gate;
            std::map<std::uintptr_t,std::weak_ptr<State>> Slots;
            std::uintptr_t Next=1;
        };
        // HCS does not document a v2 unregister/drain API. Keep dispatch storage
        // and a DLL lease until process exit, including after logical removal.
        static Registry& Table(){static auto value=new Registry;return *value;}
        static HMODULE ModuleLease()noexcept
        {
            static HMODULE value=[]()noexcept -> HMODULE
            {
                // Also pin the module containing Notify if this header is ever
                // hosted in a DLL; late callbacks cannot enter unloaded code.
                HMODULE code=nullptr;
                if(!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                    reinterpret_cast<LPCWSTR>(&Notify),&code))return nullptr;
                return ::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            }();
            return value;
        }
        static void CALLBACK Notify(HCS_EVENT* event,void* context)noexcept
        {
            if(!event)return;
            try
            {
                std::shared_ptr<State> state;
                {
                    auto& table=Table();std::unique_lock lock(table.Gate,std::try_to_lock);
                    if(!lock.owns_lock())return; // polling covers a lost hint
                    auto found=table.Slots.find(reinterpret_cast<std::uintptr_t>(context));
                    if(found==table.Slots.end())return;state=found->second.lock();
                }
                if(!state)return;
                // No JSON, allocation, HCS calls, stream stop, or worker wait.
                if(event->Type==HcsEventProcessExited)state->ExitHint.store(true,std::memory_order_release);
                else if(event->Type==HcsEventServiceDisconnect)state->Disconnected.store(true,std::memory_order_release);
            }
            catch(...){} // notifications never cross the native ABI with exceptions
        }
        std::shared_ptr<State> Events;
        std::uintptr_t Token=0;
        HRESULT Status=E_PENDING;
    public:
        using SetCallback=decltype(&::HcsSetProcessCallback);
        ProcessCallback()=default;
        ProcessCallback(ProcessCallback const&)=delete;
        ProcessCallback& operator=(ProcessCallback const&)=delete;
        ~ProcessCallback(){Remove();}
        void Attach(HCS_PROCESS process,SetCallback set)noexcept
        {
            if(Token||!process)return;
            if(!set||!ModuleLease()){Status=HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);return;}
            try
            {
                Events=std::make_shared<State>();
                {
                    auto& table=Table();std::lock_guard lock(table.Gate);
                    if(table.Next==UINTPTR_MAX){Status=HRESULT_FROM_WIN32(ERROR_TOO_MANY_SESS);return;}
                    auto token=table.Next++;table.Slots.emplace(token,Events);Token=token;
                }
                // Never enable operation callbacks: Operation owns its callbacks.
                Status=set(process,HcsEventOptionNone,reinterpret_cast<void*>(Token),Notify);
                if(FAILED(Status))Remove();
            }
            catch(...){Status=E_OUTOFMEMORY;Remove();}
        }
        void Remove()noexcept
        {
            // Logical unregister: prevent new dispatch before native handle close.
            // An in-flight dispatch holds only a private State lease. It can finish
            // after this call, with no owner access and no need to block/drain it.
            if(Token)
            {
                auto& table=Table();std::lock_guard lock(table.Gate);
                table.Slots.erase(Token);Token=0;
            }
            Events.reset();
        }
        bool ExitHint()const noexcept{return Events&&Events->ExitHint.load(std::memory_order_acquire);}
        bool Disconnected()const noexcept{return Events&&Events->Disconnected.load(std::memory_order_acquire);}
        bool Registered()const noexcept{return Token!=0;}
        HRESULT RegistrationStatus()const noexcept{return Status;}
#ifdef NANABOX_TEST
        // Fake SetCallback can retain callback/context and deliver late events.
        // This seam avoids loading/calling a native HCS export in mock fixtures.
        void AttachForTest(HCS_PROCESS process,SetCallback set)
        {
            if(Token||!process||!set)throw std::bad_alloc();
            Events=std::make_shared<State>();auto& table=Table();
            {std::lock_guard lock(table.Gate);if(table.Next==UINTPTR_MAX)throw std::bad_alloc();
                auto token=table.Next++;table.Slots.emplace(token,Events);Token=token;}
            Status=set(process,HcsEventOptionNone,reinterpret_cast<void*>(Token),Notify);
            if(FAILED(Status))Remove();
        }
#endif
    };
}
