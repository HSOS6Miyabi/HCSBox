#pragma once

#include <Windows.h>
#include <winrt/base.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <filesystem>
#include <string>
#include <vector>

namespace NanaBox
{
// UI-thread launch debounce only. RuntimeVmMutexName remains the VM owner gate.
class WorkspaceLaunchAdmission
{
    struct Entry
    {
        std::wstring Identity, OwnerMutex;
        winrt::handle Child;
        ULONGLONG Started = 0;
        bool OwnerObserved = false;
        std::shared_ptr<std::atomic_bool> RpcCompleted;
    };
    std::vector<Entry> Entries;

    static bool Same(std::wstring const& first, std::wstring const& second)
    {
        return ::CompareStringOrdinal(first.c_str(), -1, second.c_str(), -1, TRUE) == CSTR_EQUAL;
    }

public:
    static std::wstring Identity(std::wstring const& path)
    {
        return std::filesystem::weakly_canonical(std::filesystem::absolute(path)).wstring();
    }

    void Release(std::wstring const& identity)
    {
        std::erase_if(Entries, [&](auto const& entry) { return Same(entry.Identity, identity); });
    }

    bool Acquire(std::wstring const& identity, std::shared_ptr<std::atomic_bool> rpcCompleted = {})
    {
        auto expired = [](auto& entry)
        {
            // Background RPCs only signal their own completion. The admission
            // entries are always inspected and removed on the UI thread.
            if (entry.RpcCompleted) return entry.RpcCompleted->load();
            if (!entry.Child) return false; // A synchronous launch is still on the stack.
            if (::WaitForSingleObject(entry.Child.get(), 0) == WAIT_OBJECT_0) return true;
            winrt::handle owner(::OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, entry.OwnerMutex.c_str()));
            if (owner)
            {
                auto wait = ::WaitForSingleObject(owner.get(), 0);
                if (wait == WAIT_TIMEOUT) { entry.OwnerObserved = true; return false; }
                if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
                {
                    ::ReleaseMutex(owner.get());
                    if (entry.OwnerObserved) return true;
                }
            }
            else if (entry.OwnerObserved && ::GetLastError() == ERROR_FILE_NOT_FOUND) return true;
            // A failed initialization may leave an error window alive. Never
            // retain this UI debounce forever when no owner was observed.
            return !entry.OwnerObserved && ::GetTickCount64() - entry.Started >= 30000;
        };
        for (auto current = Entries.begin(); current != Entries.end();)
            if (expired(*current)) current = Entries.erase(current);
            else ++current;
        if (std::any_of(Entries.begin(), Entries.end(), [&](auto const& entry) { return Same(entry.Identity, identity); })) return false;
        Entries.push_back({identity});
        Entries.back().RpcCompleted = std::move(rpcCompleted);
        return true;
    }

    void RetainChild(std::wstring const& identity, winrt::handle child, std::wstring ownerMutex)
    {
        auto found = std::find_if(Entries.begin(), Entries.end(), [&](auto const& entry) { return Same(entry.Identity, identity); });
        if (found == Entries.end()) return;
        found->OwnerMutex = std::move(ownerMutex);
        found->Started = ::GetTickCount64();
        found->Child = std::move(child);
    }
};
}
