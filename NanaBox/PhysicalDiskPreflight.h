// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <winioctl.h>
#include <winrt/base.h>
#include <string>
#include <cstring>

namespace NanaBox
{
// Observation only. The user prepares the whole disk offline separately.
// Never offline, dismount, unlock, format or change attributes automatically.
namespace PhysicalDiskPreflight
{
    inline void InvalidDisk()
    {
        throw winrt::hresult_invalid_argument(L"Select a whole offline physical disk with a hardware-derived identity and confirm its identity again.");
    }

    inline DWORD DiskNumberFromPath(std::wstring const& path)
    {
        constexpr wchar_t prefix[] = L"\\\\.\\PhysicalDrive";
        constexpr size_t prefixLength = sizeof(prefix) / sizeof(wchar_t) - 1;
        if (path.size() <= prefixLength ||
            ::_wcsnicmp(path.c_str(), prefix, prefixLength) != 0)
            InvalidDisk();
        DWORD result = 0;
        for (size_t index = prefixLength; index < path.size(); ++index)
        {
            auto ch = path[index];
            if (ch < L'0' || ch > L'9' || result > (MAXDWORD - (ch - L'0')) / 10)
                InvalidDisk();
            result = result * 10 + (ch - L'0');
        }
        return result;
    }

    inline winrt::handle Open(std::wstring const& path)
    {
        DiskNumberFromPath(path);
        winrt::handle disk(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        if (disk.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        return disk;
    }

    inline STORAGE_DEVICE_NUMBER_EX QueryIdentity(HANDLE disk, DWORD pathNumber)
    {
        STORAGE_DEVICE_NUMBER_EX number{};
        DWORD returned = 0;
        winrt::check_bool(::DeviceIoControl(disk, IOCTL_STORAGE_GET_DEVICE_NUMBER_EX,
            nullptr, 0, &number, sizeof(number), &returned, nullptr));
        GUID empty{};
        if (returned != sizeof(number) || number.Version != sizeof(number) ||
            number.Size != sizeof(number) || number.DeviceType != FILE_DEVICE_DISK ||
            (number.PartitionNumber != 0 && number.PartitionNumber != MAXDWORD) ||
            number.DeviceNumber != pathNumber ||
            // A random GUID (missing hardware ID or a detected conflict) is not
            // persistent. A disk number is only a route, never an identity.
            (number.Flags & ~STORAGE_DEVICE_FLAGS_PAGE_83_DEVICEGUID) != 0 ||
            std::memcmp(&number.DeviceGuid, &empty, sizeof(empty)) == 0)
            InvalidDisk();
        return number;
    }

    inline std::string Identity(STORAGE_DEVICE_NUMBER_EX const& number)
    {
        // Fixed, versioned representation; contains no route/device number.
        std::string result = "StorageDeviceGuid:v1:";
        constexpr char hex[] = "0123456789abcdef";
        auto bytes = reinterpret_cast<unsigned char const*>(&number.DeviceGuid);
        for (size_t index = 0; index < sizeof(number.DeviceGuid); ++index)
        { result += hex[bytes[index] >> 4]; result += hex[bytes[index] & 15]; }
        return result;
    }

    inline bool Same(STORAGE_DEVICE_NUMBER_EX const& left, STORAGE_DEVICE_NUMBER_EX const& right)
    {
        return left.DeviceNumber == right.DeviceNumber && left.Flags == right.Flags &&
            std::memcmp(&left.DeviceGuid, &right.DeviceGuid, sizeof(left.DeviceGuid)) == 0;
    }

    inline STORAGE_DEVICE_NUMBER_EX Observe(HANDLE disk, DWORD pathNumber)
    {
        auto before = QueryIdentity(disk, pathNumber);
        GET_DISK_ATTRIBUTES attributes{};
        attributes.Version = sizeof(attributes);
        DWORD returned = 0;
        winrt::check_bool(::DeviceIoControl(disk, IOCTL_DISK_GET_DISK_ATTRIBUTES,
            nullptr, 0, &attributes, sizeof(attributes), &returned, nullptr));
        if (returned != sizeof(attributes) || attributes.Version != sizeof(attributes))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        if (!(attributes.Attributes & DISK_ATTRIBUTE_OFFLINE))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
                L"Prepare the physical disk offline before assigning it to a virtual machine.");
        auto after = QueryIdentity(disk, pathNumber);
        if (!Same(before, after)) InvalidDisk();
        return after;
    }
}

inline std::string CaptureOfflinePhysicalDiskIdentity(std::wstring const& path)
{
    auto disk = PhysicalDiskPreflight::Open(path);
    return PhysicalDiskPreflight::Identity(PhysicalDiskPreflight::Observe(
        disk.get(), PhysicalDiskPreflight::DiskNumberFromPath(path)));
}

// Retained as an observation-only API. Granting VM access requires an explicit
// persisted identity through AuthorizedOfflinePhysicalDisk below.
inline void RequireOfflinePhysicalDisk(std::wstring const& path)
{
    CaptureOfflinePhysicalDiskIdentity(path);
}

class AuthorizedOfflinePhysicalDisk
{
    std::wstring m_path;
    winrt::handle m_disk;
    STORAGE_DEVICE_NUMBER_EX m_identity{};
public:
    AuthorizedOfflinePhysicalDisk(std::wstring const& path, std::string const& expectedIdentity)
        : m_path(path)
    {
        if (expectedIdentity.empty()) PhysicalDiskPreflight::InvalidDisk();
        m_disk = PhysicalDiskPreflight::Open(path);
        m_identity = PhysicalDiskPreflight::Observe(m_disk.get(),
            PhysicalDiskPreflight::DiskNumberFromPath(path));
        if (PhysicalDiskPreflight::Identity(m_identity) != expectedIdentity)
            PhysicalDiskPreflight::InvalidDisk();
    }

    void Revalidate() const
    {
        auto number = PhysicalDiskPreflight::DiskNumberFromPath(m_path);
        // Keep the original handle alive and re-open the path immediately before
        // authorization, so route reuse is checked independently of that handle.
        auto current = PhysicalDiskPreflight::Open(m_path);
        auto held = PhysicalDiskPreflight::Observe(m_disk.get(), number);
        auto routed = PhysicalDiskPreflight::Observe(current.get(), number);
        if (!PhysicalDiskPreflight::Same(m_identity, held) ||
            !PhysicalDiskPreflight::Same(m_identity, routed))
            PhysicalDiskPreflight::InvalidDisk();
    }
};
}
