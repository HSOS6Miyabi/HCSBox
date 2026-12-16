// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "ManagedStatusRegistrationId.h"
#include "NanaBoxResources.h"
#include <optional>
#include <utility>

namespace NanaBox
{
    struct ManagedStatusDialog
    {
        bool Chinese;
        std::wstring Id;

        wchar_t const* Text(wchar_t const* en,wchar_t const* zh) const noexcept {return Chinese?zh:en;}

        static INT_PTR CALLBACK Dispatch(HWND window,UINT message,WPARAM command,LPARAM argument) noexcept
        {
            if(message==WM_INITDIALOG)
            {
                auto* state=reinterpret_cast<ManagedStatusDialog*>(argument);
                if(!state)return FALSE;
                ::SetWindowLongPtrW(window,DWLP_USER,reinterpret_cast<LONG_PTR>(state));
                ::SetWindowTextW(window,state->Text(L"HCSBox · Check shutdown availability",L"HCSBox · 检查关机可用性"));
                ::SetDlgItemTextW(window,IDC_MANAGED_STATUS_LABEL,state->Text(
                    L"Paste the VM registration ID supplied by your administrator. This will not send a shutdown request.",
                    L"请粘贴管理员提供的虚拟机注册 ID。检查不会发送关机请求。"));
                ::SetDlgItemTextW(window,IDOK,state->Text(L"&Check",L"检查(&C)"));
                ::SetDlgItemTextW(window,IDCANCEL,state->Text(L"Cancel",L"取消"));
                ::SendDlgItemMessageW(window,IDC_MANAGED_STATUS_ID,EM_SETLIMITTEXT,80,0);
                auto const input=::GetDlgItem(window,IDC_MANAGED_STATUS_ID);
                if(input){::SetFocus(input);return FALSE;}
                return TRUE;
            }
            if(message==WM_CLOSE||(message==WM_COMMAND&&LOWORD(command)==IDCANCEL))
            {
                ::EndDialog(window,IDCANCEL);
                return TRUE;
            }
            if(message!=WM_COMMAND||LOWORD(command)!=IDOK||HIWORD(command)!=BN_CLICKED)return FALSE;
            auto* state=reinterpret_cast<ManagedStatusDialog*>(::GetWindowLongPtrW(window,DWLP_USER));
            if(!state)return FALSE;
            try
            {
                wchar_t text[81]{};
                auto const length=::GetDlgItemTextW(window,IDC_MANAGED_STATUS_ID,text,ARRAYSIZE(text));
                state->Id=ManagedStatusRegistrationId(std::wstring_view(text,static_cast<std::size_t>(length)));
                if(!state->Id.empty())
                {
                    ::EndDialog(window,IDOK);
                    return TRUE;
                }
                ::SetDlgItemTextW(window,IDC_MANAGED_STATUS_ERROR,state->Text(
                    L"Enter a valid VM registration GUID.",L"请输入有效的虚拟机注册 GUID。"));
                ::SetFocus(::GetDlgItem(window,IDC_MANAGED_STATUS_ID));
            }
            catch (...)
            {
                ::EndDialog(window,IDCANCEL);
            }
            return TRUE;
        }
    };

    inline std::optional<std::wstring> PromptManagedStatusRegistrationId(bool chinese)
    {
        ManagedStatusDialog state{chinese,{}};
        auto result=::DialogBoxParamW(::GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDD_MANAGED_STATUS),nullptr,
            ManagedStatusDialog::Dispatch,reinterpret_cast<LPARAM>(&state));
        if(result==-1)winrt::throw_last_error();
        if(result!=IDOK||state.Id.empty())return std::nullopt;
        return std::move(state.Id);
    }
}
