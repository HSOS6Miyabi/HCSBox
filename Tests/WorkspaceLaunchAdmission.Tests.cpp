// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "WorkspaceLaunchAdmission.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (!Value)
        {
            ++Failures;
            std::cerr << "FAIL: " << Name << '\n';
        }
    }

    struct OwnerThreadArguments
    {
        HANDLE Mutex;
        HANDLE Ready;
        HANDLE Release;
    };

    DWORD WINAPI HoldOwnerMutex(void* Parameter)
    {
        auto Arguments = *static_cast<OwnerThreadArguments*>(Parameter);
        if (::WaitForSingleObject(Arguments.Mutex, INFINITE) != WAIT_OBJECT_0) return 1;
        ::SetEvent(Arguments.Ready);
        ::WaitForSingleObject(Arguments.Release, INFINITE);
        return ::ReleaseMutex(Arguments.Mutex) ? 0 : 2;
    }
}

int wmain(int ArgumentCount, wchar_t** Arguments)
{
    if (ArgumentCount == 2 && std::wstring(Arguments[1]) == L"--child")
    {
        ::Sleep(5000);
        return 0;
    }

    std::filesystem::path Root;
    try
    {
        Root = std::filesystem::temp_directory_path() /
            (L"NanaBox-WorkspaceLaunchAdmission-" + std::to_wstring(::GetCurrentProcessId()));
        if (!std::filesystem::create_directory(Root))
            throw std::runtime_error("The unique workspace admission fixture directory already exists.");

        auto Configuration = Root / L"machine.7b";
        { std::ofstream File(Configuration); File << "{}"; }
        auto Alias = (Root / L"nested" / L".." / L"machine.7b").wstring();
        auto Identity = NanaBox::WorkspaceLaunchAdmission::Identity(Configuration.wstring());
        Check(Identity == NanaBox::WorkspaceLaunchAdmission::Identity(Alias),
            "canonical configuration aliases share an identity");

        NanaBox::WorkspaceLaunchAdmission Admission;
        Check(Admission.Acquire(Identity), "first acquisition succeeds");
        Check(!Admission.Acquire(NanaBox::WorkspaceLaunchAdmission::Identity(Alias)),
            "duplicate alias launch is suppressed");
        try { throw std::runtime_error("Synthetic child launch failure."); }
        catch (...) { Admission.Release(Identity); }
        Check(Admission.Acquire(Identity), "release after launch failure permits retry");
        Admission.Release(Identity);

        auto RpcCompleted = std::make_shared<std::atomic_bool>(false);
        Check(Admission.Acquire(Identity, RpcCompleted), "atomic RPC acquisition succeeds");
        Check(!Admission.Acquire(Identity), "unfinished atomic RPC suppresses reentry");
        RpcCompleted->store(true);
        Check(Admission.Acquire(Identity), "completed atomic RPC permits a new acquisition");
        Admission.Release(Identity);

        wchar_t Image[32768]{};
        auto ImageLength = ::GetModuleFileNameW(nullptr, Image, ARRAYSIZE(Image));
        Check(ImageLength != 0 && ImageLength < ARRAYSIZE(Image), "fixture executable path is available");
        if (!ImageLength || ImageLength >= ARRAYSIZE(Image)) throw std::runtime_error("Cannot locate fixture executable.");

        auto StartChild = [&]()
        {
            std::wstring Command = L"\"" + std::wstring(Image) + L"\" --child";
            STARTUPINFOW Startup{};
            Startup.cb = sizeof(Startup);
            PROCESS_INFORMATION Process{};
            Check(::CreateProcessW(Image, Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                nullptr, nullptr, &Startup, &Process) != FALSE, "external child fixture starts");
            if (Process.hThread) ::CloseHandle(Process.hThread);
            return winrt::handle(Process.hProcess);
        };

        auto OwnerChild = StartChild();
        Check(static_cast<bool>(OwnerChild), "owner handoff child handle is valid");
        Check(Admission.Acquire(Identity), "owner handoff acquisition succeeds");

        auto OwnerName = L"Local\\NanaBox.WorkspaceLaunchAdmission.Tests." + std::to_wstring(::GetCurrentProcessId());
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, OwnerName.c_str()));
        winrt::handle Ready(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        winrt::handle Release(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        OwnerThreadArguments OwnerArguments{Mutex.get(), Ready.get(), Release.get()};
        winrt::handle OwnerThread(::CreateThread(nullptr, 0, HoldOwnerMutex, &OwnerArguments, 0, nullptr));
        Check(Mutex && Ready && Release && OwnerThread, "owner fixture handles are available");
        if (!(Mutex && Ready && Release && OwnerThread)) throw std::runtime_error("Cannot create owner fixture handles.");
        Check(::WaitForSingleObject(Ready.get(), 2000) == WAIT_OBJECT_0, "separate owner thread acquires mutex");

        Admission.RetainChild(Identity, std::move(OwnerChild), OwnerName);
        Check(!Admission.Acquire(Identity), "retained child suppresses while VM owner mutex is held");
        ::SetEvent(Release.get());
        Check(::WaitForSingleObject(OwnerThread.get(), 2000) == WAIT_OBJECT_0, "owner thread releases mutex");
        Check(Admission.Acquire(Identity), "owner mutex handoff releases UI admission while child remains alive");
        Admission.Release(Identity);

        auto ExitingChild = StartChild();
        Check(static_cast<bool>(ExitingChild), "child exit fixture handle is valid");
        Check(Admission.Acquire(Identity), "child exit acquisition succeeds");
        auto MissingOwner = L"Local\\NanaBox.WorkspaceLaunchAdmission.Missing." + std::to_wstring(::GetCurrentProcessId());
        Admission.RetainChild(Identity, std::move(ExitingChild), MissingOwner);
        Check(!Admission.Acquire(Identity), "live child suppresses duplicate start before owner appears");
        auto ChildExitDeadline = ::GetTickCount64() + 10000;
        bool ChildExitReleased = false;
        while (::GetTickCount64() < ChildExitDeadline && !ChildExitReleased)
        {
            ChildExitReleased = Admission.Acquire(Identity);
            if (!ChildExitReleased) ::Sleep(50);
        }
        Check(ChildExitReleased, "child exit releases retained admission");
        if (ChildExitReleased) Admission.Release(Identity);
    }
    catch (std::exception const& Error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED: " << Error.what() << '\n';
    }

    if (!Root.empty())
    {
        std::error_code Error;
        std::filesystem::remove_all(Root, Error);
    }
    std::cout << "WorkspaceLaunchAdmission: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
