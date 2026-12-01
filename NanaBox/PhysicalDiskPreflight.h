// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <winioctl.h>
#include <winrt/base.h>
#include <string>

namespace NanaBox
{
// Observation only: the user prepares a whole physical disk offline separately.
// Never offline, dismount, unlock, format or change attributes automatically.
inline void RequireOfflinePhysicalDisk(std::wstring const& path)
{
    if(path.empty()||path.find(L'\0')!=path.npos)
        throw winrt::hresult_invalid_argument(L"Select a whole offline physical disk.");
    winrt::handle disk(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
    if(disk.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    STORAGE_DEVICE_NUMBER number{};DWORD returned=0;
    winrt::check_bool(::DeviceIoControl(disk.get(),IOCTL_STORAGE_GET_DEVICE_NUMBER,
        nullptr,0,&number,sizeof(number),&returned,nullptr));
    if(returned!=sizeof(number)||number.DeviceType!=FILE_DEVICE_DISK||
        (number.PartitionNumber!=0&&number.PartitionNumber!=MAXDWORD))
        throw winrt::hresult_invalid_argument(L"Physical passthrough requires a whole disk, not a file or partition.");
    GET_DISK_ATTRIBUTES attributes{};attributes.Version=sizeof(attributes);returned=0;
    winrt::check_bool(::DeviceIoControl(disk.get(),IOCTL_DISK_GET_DISK_ATTRIBUTES,
        nullptr,0,&attributes,sizeof(attributes),&returned,nullptr));
    if(returned!=sizeof(attributes)||attributes.Version!=sizeof(attributes))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    if(!(attributes.Attributes&DISK_ATTRIBUTE_OFFLINE))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Prepare the physical disk offline before assigning it to a virtual machine.");
}
}
