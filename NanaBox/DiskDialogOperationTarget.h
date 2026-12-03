#pragma once
#include "Utils.h"
#include <Mile.Helpers.h>
#include <Windows.h>
#include <CommCtrl.h>
#include <winrt/base.h>
#include <atomic>
#include <functional>
#include <memory>
#include <limits>
#include <mutex>
#include <vector>

namespace NanaBox
{
// Only disk-operation completion notifications use this owner-thread target.
// A retained token belongs to one window lifetime, never to a recycled HWND.
class DiskDialogOperationTarget
{
    HWND Window;
    DWORD OwnerThread;
    UINT_PTR Token;
    std::atomic<bool> Alive{true};
    std::mutex Lock;
    std::vector<std::function<void(HWND)>> Pending;

    static UINT_PTR NextToken()
    {
        static std::atomic<UINT_PTR> next{1};
        auto value = next.load();
        do
        {
            if (value == (std::numeric_limits<UINT_PTR>::max)())
                winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        } while (!next.compare_exchange_weak(value, value + 1));
        return value;
    }

    static UINT Message()
    {
        static UINT const value = ::RegisterWindowMessageW(L"NanaBox.DiskDialog.OperationCompleted.v1");
        return value;
    }

    static LRESULT CALLBACK Dispatch(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR id, DWORD_PTR data)
    {
        auto holder = reinterpret_cast<std::shared_ptr<DiskDialogOperationTarget>*>(data);
        auto target = *holder;
        if (message == Message() && wparam == id)
        {
            std::vector<std::function<void(HWND)>> pending;
            { std::lock_guard guard(target->Lock); pending.swap(target->Pending); }
            for (auto& notify : pending)
                if (target->IsCurrentOwner()) notify(window);
            return 0;
        }
        if (message == WM_NCDESTROY)
        {
            target->Alive.store(false);
            { std::lock_guard guard(target->Lock); target->Pending.clear(); }
            ::RemoveWindowSubclass(window, Dispatch, id);
            delete holder;
        }
        return ::DefSubclassProc(window, message, wparam, lparam);
    }

public:
    explicit DiskDialogOperationTarget(HWND window) : Window(window), OwnerThread(::GetCurrentThreadId()), Token(NextToken()) {}

    static std::shared_ptr<DiskDialogOperationTarget> Bind(HWND window)
    {
        winrt::check_bool(::GetWindowThreadProcessId(window, nullptr) == ::GetCurrentThreadId());
        winrt::check_bool(Message() != 0);
        auto target = std::make_shared<DiskDialogOperationTarget>(window);
        auto holder = std::make_unique<std::shared_ptr<DiskDialogOperationTarget>>(target);
        auto id = target->Token;
        winrt::check_bool(::SetWindowSubclass(window, Dispatch, id, reinterpret_cast<DWORD_PTR>(holder.get())));
        holder.release();
        return target;
    }

    bool IsCurrentOwner() const noexcept
    {
        return Alive.load() && ::GetCurrentThreadId() == OwnerThread;
    }

    void Post(std::function<void(HWND)> notify)
    {
        {
            std::lock_guard guard(Lock);
            if (!Alive.load()) return;
            Pending.push_back(std::move(notify));
        }
        // If destruction races this post, a recycled window has another token
        // and cannot consume this target's callbacks. No payload pointer is sent.
        if (!::PostMessageW(Window, Message(), Token, 0))
        {
            std::lock_guard guard(Lock);
            Pending.clear();
        }
    }
};

inline winrt::fire_and_forget CompleteDiskDialogOperation(
    std::shared_ptr<DiskDialogOperationTarget> target, HWND window, DWORD error,
    winrt::hstring path, winrt::hstring instruction, winrt::hstring content,
    winrt::weak_ref<winrt::Windows::UI::Xaml::Controls::Button> button = {})
{
    // A normal coroutine function owns its parameters across suspension; no
    // coroutine lambda retains captures from a destroyed completion callback.
    if (!target->IsCurrentOwner()) co_return;
    if (auto control = button.get()) control.IsEnabled(true);
    if (error != ERROR_SUCCESS)
    {
        ::ShowErrorMessageDialog(window, winrt::hresult_error(HRESULT_FROM_WIN32(error)));
        co_return;
    }
    try
    {
        co_await ::ShowModernMessageBoxAsync(window,
            winrt::hstring(Mile::FormatWideString(content.c_str(), path.c_str())), instruction, MB_OK);
    }
    catch (...)
    {
        if (!target->IsCurrentOwner()) co_return;
        throw;
    }
    if (target->IsCurrentOwner()) ::SendMessageW(window, WM_CLOSE, 0, 0);
}
}
