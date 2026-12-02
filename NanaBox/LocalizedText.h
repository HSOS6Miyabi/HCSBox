// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <winrt/base.h>
#include <Mile.Helpers.CppWinRT.h>
#include <string_view>

namespace NanaBox
{
// PRI resources remain authoritative. Portable desktop launches can lack a
// usable MRT map; keep their code-created labels readable using these same
// en/zh-Hans RESW values instead of displaying a resource identifier.
inline winrt::hstring GetAppLocalizedString(winrt::hstring const& resource, winrt::hstring const& explicitFallback = {})
{
    struct Entry { std::wstring_view Key; wchar_t const* English; wchar_t const* Chinese; };
    static constexpr Entry entries[] = {
        {L"AboutPage/GridTitleTextBlock/Text", L"About NanaBox", L"\u5173\u4e8e NanaBox"},
        {L"CompactVirtualHardDiskWizard/PathTip", L"Please select a VHD or VHDX virtual hard disk for compacting, or close this dialog to cancel", L"\u8bf7\u9009\u62e9\u9700\u8981\u8fdb\u884c\u538b\u7f29\u7684 VHD \u6216 VHDX \u865a\u62df\u786c\u76d8\uff0c\u6216\u5173\u95ed\u6b64\u5bf9\u8bdd\u6846\u4ee5\u53d6\u6d88\u64cd\u4f5c"},
        {L"CompactVirtualHardDiskWizard/SuccessContextText", L"The virtual hard disk at %s has been successfully compacted.", L"\u4f4d\u4e8e %s \u7684\u865a\u62df\u786c\u76d8\u6587\u4ef6\u5df2\u6210\u529f\u538b\u7f29\u3002"},
        {L"CompactVirtualHardDiskWizard/SuccessInstructionText", L"Compact Virtual Hard Disk Completed.", L"\u865a\u62df\u786c\u76d8\u5b8c\u6210\u538b\u7f29"},
        {L"ExitConfirmationPage/GridTitleTextBlock/Text", L"The virtual machine is still powered on", L"\u865a\u62df\u673a\u4ecd\u7136\u5904\u4e8e\u5f00\u542f\u72b6\u6001"},
        {L"MainWindow/DisplayZoomReadFailed", L"Could not read saved zoom. Using 100%.", L"\u65e0\u6cd5\u8bfb\u53d6\u5df2\u4fdd\u5b58\u7684\u7f29\u653e\u6bd4\u4f8b\uff0c\u5df2\u4f7f\u7528 100%\u3002"},
        {L"MainWindow/DisplayZoomSaveFailed", L"Zoom applies to this window, but could not be saved.", L"\u7f29\u653e\u5df2\u5e94\u7528\u4e8e\u5f53\u524d\u7a97\u53e3\uff0c\u4f46\u65e0\u6cd5\u4fdd\u5b58\u3002"},
        {L"MainWindow/DisplayZoomApplyFailed", L"Could not apply display zoom.", L"\u65e0\u6cd5\u5e94\u7528\u663e\u793a\u7f29\u653e\u3002"},
        {L"MainWindow/DisplayZoomLimited", L"This Remote Desktop control does not support magnification above 100%.", L"\u6b64\u8fdc\u7a0b\u684c\u9762\u63a7\u4ef6\u4e0d\u652f\u6301\u8d85\u8fc7 100% \u7684\u653e\u5927\u3002"},
        {L"MainWindow/ConnectAdapter", L"Connect", L"\u8fde\u63a5"},
        {L"MainWindow/ConnectRequiresStoppedGuest", L"Connect (apply while stopped)", L"\u8fde\u63a5\uff08\u9700\u505c\u673a\u5e94\u7528\uff09"},
        {L"MainWindow/DisconnectAdapter", L"Disconnect", L"\u65ad\u5f00"},
        {L"MainWindow/ForcePowerOffConfirm", L"Force power off the virtual machine? Unsaved guest data may be lost.", L"\u662f\u5426\u5f3a\u5236\u5173\u95ed\u865a\u62df\u673a\u7535\u6e90\uff1f\u5ba2\u6237\u673a\u672a\u4fdd\u5b58\u7684\u6570\u636e\u53ef\u80fd\u4e22\u5931\u3002"},
        {L"MainWindow/ForceRestartConfirm", L"Force restart this virtual machine? Unsaved guest data may be lost.", L"\u662f\u5426\u5f3a\u5236\u91cd\u542f\u865a\u62df\u673a\uff1f\u5ba2\u6237\u673a\u672a\u4fdd\u5b58\u7684\u6570\u636e\u53ef\u80fd\u4e22\u5931\u3002"},
        {L"MainWindow/NetworkAdapter", L"Network adapter", L"\u7f51\u7edc\u9002\u914d\u5668"},
        {L"Messages/AccessDeniedContentText", L"Run NanaBox as administrator to manage virtual machines and host resources.", L"\u8bf7\u4ee5\u7ba1\u7406\u5458\u6743\u9650\u8fd0\u884c NanaBox\uff0c\u4ee5\u7ba1\u7406\u865a\u62df\u673a\u53ca\u5bbf\u4e3b\u8d44\u6e90\u3002"},
        {L"Messages/AccessDeniedInstructionText", L"You do not have permission to run NanaBox.", L"\u4f60\u6ca1\u6709\u8fd0\u884c NanaBox \u7684\u6743\u9650\u3002"},
        {L"Messages/ErrorInstructionText", L"Error", L"\u9519\u8bef"},
        {L"Messages/HyperVNotAvailableContentText", L"NanaBox requires the Virtual Machine Platform features of Windows. Enable these features and then try running NanaBox again.", L"NanaBox \u9700\u8981 Windows \u4e0b\u7684\u865a\u62df\u673a\u5e73\u53f0\u529f\u80fd\u3002\u542f\u7528\u8fd9\u4e9b\u529f\u80fd\uff0c\u7136\u540e\u518d\u6b21\u5c1d\u8bd5\u8fd0\u884c NanaBox\u3002"},
        {L"Messages/HyperVNotAvailableInstructionText", L"Hyper-V is not enabled.", L"Hyper-V \u672a\u542f\u7528\u3002"},
        {L"Messages/VirtualMachineConnectionFailedContentText", L"NanaBox could not establish a basic session connection because the certificate normally configured by the Virtual Machine Management Service could not be configured. If the problem persists after trying again, please report it at https://github.com/HSOS6Miyabi/HCSBox/issues.", L"NanaBox \u65e0\u6cd5\u5efa\u7acb\u57fa\u672c\u4f1a\u8bdd\u8fde\u63a5\uff0c\u56e0\u4e3a\u901a\u5e38\u7531\u865a\u62df\u673a\u7ba1\u7406\u670d\u52a1\u914d\u7f6e\u7684\u8bc1\u4e66\u672a\u80fd\u6210\u529f\u914d\u7f6e\u3002\u5982\u679c\u91cd\u8bd5\u540e\u95ee\u9898\u4ecd\u7136\u5b58\u5728\uff0c\u8bf7\u524d\u5f80 https://github.com/HSOS6Miyabi/HCSBox/issues \u62a5\u544a\u6b64\u95ee\u9898\u3002"},
        {L"Messages/VirtualMachineConnectionFailedInstructionText", L"Unable to connect to virtual machine", L"\u65e0\u6cd5\u8fde\u63a5\u865a\u62df\u673a"},
        {L"NewVirtualHardDiskPage/GridTitleTextBlock/Text", L"Create Virtual Hard Disk", L"\u521b\u5efa\u865a\u62df\u78c1\u76d8"},
        {L"NewVirtualHardDiskPage/SuccessContentText", L"The virtual hard disk file at %s has been successfully created.", L"\u4f4d\u4e8e %s \u7684\u865a\u62df\u786c\u76d8\u6587\u4ef6\u5df2\u6210\u529f\u521b\u5efa\u3002"},
        {L"NewVirtualHardDiskPage/SuccessInstructionText", L"Create Virtual Hard Disk Completed", L"\u521b\u5efa\u865a\u62df\u786c\u76d8\u5df2\u5b8c\u6210"},
        {L"ResizeVirtualHardDiskPage/GridTitleTextBlock/Text", L"Resize Virtual Hard Disk", L"\u8c03\u6574\u865a\u62df\u78c1\u76d8\u5927\u5c0f"},
        {L"ResizeVirtualHardDiskPage/SuccessContentText", L"The virtual hard disk file at %s has been successfully resize.", L"\u4f4d\u4e8e %s \u7684\u865a\u62df\u786c\u76d8\u6587\u4ef6\u5df2\u6210\u529f\u8c03\u6574\u5927\u5c0f\u3002"},
        {L"ResizeVirtualHardDiskPage/SuccessInstructionText", L"Resize Virtual Hard Disk Completed", L"\u865a\u62df\u786c\u76d8\u5df2\u8c03\u6574\u5b8c\u6210\u5927\u5c0f"},
    };
    if (!explicitFallback.empty()) return Mile::WinRT::GetLocalizedString(resource, explicitFallback);
    auto key = std::wstring_view(resource.c_str(), resource.size());
    for (auto const& entry : entries)
        if (entry.Key == key)
            return Mile::WinRT::GetLocalizedString(resource,
                PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? entry.Chinese : entry.English);
    return Mile::WinRT::GetLocalizedString(resource);
}
}
