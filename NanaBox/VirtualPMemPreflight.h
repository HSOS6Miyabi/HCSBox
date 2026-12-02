// Base: f360bff016775a7577dec87219a3fe723778a087
// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "VirtualPMemConfiguration.h"
#include "Utils.h"
#include "CheckpointDiskConsolidation.h"
#include <Windows.h>
#include <virtdisk.h>
#include <winrt/base.h>
#include <functional>
#include <filesystem>
#include <memory>
#include <set>
#include <vector>
#pragma comment(lib, "virtdisk.lib")

namespace NanaBox
{
    struct VirtualPMemFileProbe
    {
        std::wstring Path;
        std::string Identity;
        std::uint64_t Length = 0;
        std::optional<std::wstring> Parent;
        // Native implementation owns leaf + all ancestor handles here.
        std::shared_ptr<void> Lease;
    };
    struct VirtualPMemProbeOperations
    {
        // No mutation. Caller requests a file access check and optional VHD
        // format/parent inspection; returned lease must pin the actual path.
        std::function<VirtualPMemFileProbe(std::wstring const&, bool,
            std::optional<VirtualPMemImageFormat>, bool)> Probe;
        std::function<void(VirtualPMemFileProbe const&)> Verify;
    };
    inline VirtualPMemProbeOperations NativeVirtualPMemProbeOperations()
    {
        struct Pin { winrt::handle Handle; std::wstring Path; std::string Identity; bool Directory; };
        struct Lease { std::vector<Pin> Pins; std::uint64_t Length = 0; };
        auto identity = [](HANDLE handle, bool directory)
        {
            FILE_ATTRIBUTE_TAG_INFO attributes{}; FILE_STANDARD_INFO standard{}; FILE_ID_INFO id{};
            winrt::check_bool(::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)));
            winrt::check_bool(::GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard)));
            winrt::check_bool(::GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)));
            if ((attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                static_cast<bool>(attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory ||
                standard.DeletePending || standard.EndOfFile.QuadPart < 0)
                throw winrt::hresult_access_denied(L"VirtualPMem requires regular files and ancestors without reparse points.");
            std::string result(reinterpret_cast<char const*>(&id.VolumeSerialNumber), sizeof(id.VolumeSerialNumber));
            result.append(reinterpret_cast<char const*>(id.FileId.Identifier), sizeof(id.FileId.Identifier));
            return result;
        };
        auto pin = [identity](std::wstring const& path, bool directory)
        {
            winrt::handle handle(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr));
            if (handle.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            auto id = identity(handle.get(), directory);
            return Pin{std::move(handle), path, std::move(id), directory};
        };
        VirtualPMemProbeOperations operations;
        operations.Probe = [pin](std::wstring const& path, bool readOnly,
            std::optional<VirtualPMemImageFormat> format, bool inspectDisk)
        {
            // Only ordinary local absolute paths are admitted. A device path,
            // ADS, UNC link or relative root cannot bypass ancestor pinning.
            if (path.size() < 4 || path.size() > 32767 || path[1] != L':' || path[2] != L'\\' ||
                path.find(L':', 2) != path.npos || path.find(L'\0') != path.npos)
                throw winrt::hresult_invalid_argument(L"VirtualPMem backing requires an ordinary local absolute filename.");
            auto lease = std::make_shared<Lease>();
            std::vector<std::wstring> ancestors;
            for (auto directory = std::filesystem::path(path).parent_path(); !directory.empty();)
            {
                ancestors.push_back(directory.wstring());
                if (ancestors.size() > 128) throw winrt::hresult_invalid_argument();
                auto parent = directory.parent_path(); if (parent == directory) break; directory = std::move(parent);
            }
            // Root first: a later ancestor cannot be renamed while descending.
            for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) lease->Pins.push_back(pin(*it, true));
            lease->Pins.push_back(pin(path, false));
            VirtualPMemFileProbe result; result.Path = path; result.Identity = lease->Pins.back().Identity;
            FILE_STANDARD_INFO standard{};
            winrt::check_bool(::GetFileInformationByHandleEx(lease->Pins.back().Handle.get(), FileStandardInfo, &standard, sizeof(standard)));
            result.Length = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
            lease->Length = result.Length;
            // Check desired data access without retaining a data handle that
            // could conflict with HCS's normal read/write sharing policy.
            {
                winrt::handle access(::CreateFileW(path.c_str(), GENERIC_READ | (readOnly ? 0 : GENERIC_WRITE),
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                if (access.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            }
            if (inspectDisk)
            {
                VIRTUAL_STORAGE_TYPE storage{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN, VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN};
                if (format)
                {
                    storage.DeviceId = *format == VirtualPMemImageFormat::Vhdx ? VIRTUAL_STORAGE_TYPE_DEVICE_VHDX : VIRTUAL_STORAGE_TYPE_DEVICE_VHD;
                    storage.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
                }
                OPEN_VIRTUAL_DISK_PARAMETERS parameters{}; parameters.Version = OPEN_VIRTUAL_DISK_VERSION_1;
                HANDLE raw = nullptr;
                winrt::check_win32(::OpenVirtualDisk(&storage, path.c_str(), VIRTUAL_DISK_ACCESS_GET_INFO,
                    OPEN_VIRTUAL_DISK_FLAG_NONE, &parameters, &raw));
                winrt::handle disk(raw);
                if (format && CheckpointConsolidation::Information(disk.get(), GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE).VirtualStorageType.DeviceId != storage.DeviceId)
                    throw winrt::hresult_invalid_argument(L"VirtualPMem image format does not match the declared container.");
                auto subtype = CheckpointConsolidation::Information(disk.get(), GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if (subtype == 4) result.Parent = CheckpointConsolidation::Parent(disk.get());
                else if (subtype != 2 && subtype != 3) throw winrt::hresult_invalid_argument(L"Unsupported VHD provider subtype.");
            }
            result.Lease = std::move(lease); return result;
        };
        operations.Verify = [pin, identity](VirtualPMemFileProbe const& probe)
        {
            auto lease = std::static_pointer_cast<Lease>(probe.Lease);
            if (!lease) throw winrt::hresult_invalid_argument();
            for (auto const& expected : lease->Pins)
            {
                if (identity(expected.Handle.get(), expected.Directory) != expected.Identity ||
                    pin(expected.Path, expected.Directory).Identity != expected.Identity)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"VirtualPMem file or ancestor identity changed.");
            }
            FILE_STANDARD_INFO standard{};
            winrt::check_bool(::GetFileInformationByHandleEx(lease->Pins.back().Handle.get(), FileStandardInfo, &standard, sizeof(standard)));
            if (standard.EndOfFile.QuadPart < 0 || static_cast<std::uint64_t>(standard.EndOfFile.QuadPart) != lease->Length)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"VirtualPMem backing length changed after extent admission.");
        };
        return operations;
    }

    // All planning is injected through Probe/Verify: fixtures need no file,
    // OpenVirtualDisk, ACL, HCS or administrative calls. Leases outlive Create.
    class VirtualPMemPreparedFiles
    {
        struct File { VirtualPMemFileProbe Probe; bool ReadOnly; bool NeedsGrant; };
        std::vector<File> Files;
        std::wstring WorkingDirectory;
        VirtualPMemProbeOperations Operations;
        VirtualPMemConfiguration Original;
        std::wstring Resolve(std::string const& path) const
        {
            if (path.empty() || path.find('\0') != path.npos) throw std::invalid_argument("Invalid VirtualPMem path");
            auto wide = std::filesystem::path(winrt::to_hstring(path).c_str());
            return (wide.is_absolute() ? wide : std::filesystem::path(WorkingDirectory) / wide).lexically_normal().wstring();
        }
        std::uint64_t Open(std::string const& path, VirtualPMemImageFormat format, bool readOnly)
        {
            auto resolved = Resolve(path);
            std::set<std::string> visited;
            std::uint64_t length = 0;
            bool isParent = false;
            for (;;)
            {
                if (visited.size() >= 256)
                    throw std::invalid_argument("VirtualPMem backing parent chain exceeds 256 files");
                // The declared image format applies to the mapped leaf. Parent
                // containers are inspected using the provider's actual type.
                auto accessReadOnly = readOnly || isParent;
                auto probe = Operations.Probe(resolved, accessReadOnly,
                    isParent ? std::optional<VirtualPMemImageFormat>{} : std::optional<VirtualPMemImageFormat>{format}, true);
                if (probe.Path != resolved || probe.Identity.empty() || !probe.Lease ||
                    !visited.emplace(probe.Identity).second)
                    throw std::invalid_argument("VirtualPMem probe encountered an unpinned or cyclic backing parent chain");
                for (auto const& other : Files)
                    if (other.Probe.Identity == probe.Identity && (!other.ReadOnly || !accessReadOnly))
                        throw std::invalid_argument("Writable VirtualPMem backing aliases another device, mapping or image parent");
                if (!isParent) length = probe.Length;
                auto parent = probe.Parent;
                // Parents need VM access and identity pins, but their byte
                // lengths do not add another extent to the mapped leaf.
                Files.push_back({std::move(probe), accessReadOnly, true});
                if (!parent) break;
                resolved = Resolve(winrt::to_string(*parent));
                isParent = true;
            }
            // Preflight does not establish HCS support for the image layout;
            // the backend reports the real creation result without fallback.
            return length;
        }
    public:
        explicit VirtualPMemPreparedFiles(VirtualPMemConfiguration const& value,
            std::vector<std::pair<std::string, bool>> const& existingBacking,
            std::wstring workingDirectory,
            VirtualPMemProbeOperations operations = NativeVirtualPMemProbeOperations())
            : WorkingDirectory(std::move(workingDirectory)), Operations(std::move(operations)), Original(value)
        {
            if (!value.Configured) return;
            if (!Operations.Probe || !Operations.Verify || !std::filesystem::path(WorkingDirectory).is_absolute())
                throw std::invalid_argument("VirtualPMem requires a canonical absolute working directory and file probes");
            (void)ValidateVirtualPMem(value);
            if (value.Backing && *value.Backing == VirtualPMemBacking::Physical)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), L"Physical VirtualPMem host resource admission is not implemented.");
            for (auto const& [path, readOnly] : existingBacking)
            {
                if (path.empty()) continue;
                auto current = Resolve(path); std::set<std::string> visited; bool isParent = false;
                for (;;)
                {
                    auto probe = Operations.Probe(current, true, {}, !readOnly);
                    if (probe.Path != current || probe.Identity.empty() || !probe.Lease || !visited.emplace(probe.Identity).second || visited.size() > 256)
                        throw std::invalid_argument("VirtualPMem admission encountered an unpinned, cyclic or excessive SCSI parent chain");
                    auto parent = probe.Parent;
                    Files.push_back({std::move(probe), readOnly || isParent, false});
                    if (!parent) break;
                    current = *parent; isParent = true;
                }
            }
            for (auto const& [id, device] : value.Devices)
            {
                (void)id;
                auto capacity = device.SizeBytes.value_or(value.MaximumSizeBytes.value_or(512ull * 1024 * 1024));
                if (!capacity) capacity = 512ull * 1024 * 1024;
                if (!device.HostPath.empty() && Open(device.HostPath, device.ImageFormat, device.ReadOnly) > capacity)
                    throw std::invalid_argument("VirtualPMem backing image exceeds the configured device capacity");
                std::uint64_t previousEnd = 0;
                for (auto const& [offset, mapping] : device.Mappings)
                {
                    auto length = Open(mapping.HostPath, mapping.ImageFormat, device.ReadOnly);
                    if (offset < previousEnd || offset > capacity || length > capacity - offset)
                        throw std::invalid_argument("VirtualPMem mappings overlap or exceed the configured device capacity");
                    previousEnd = offset + length;
                }
            }
            Verify();
        }
        void Verify() const { for (auto const& file : Files) Operations.Verify(file.Probe); }
        VirtualPMemConfiguration CreationConfiguration(VirtualPMemConfiguration const& current) const
        {
            if (current.Configured != Original.Configured ||
                (current.Configured && FromVirtualPMemConfiguration(current) != FromVirtualPMemConfiguration(Original)))
                throw std::invalid_argument("VirtualPMem configuration changed after read-only admission");
            auto result = current;
            for (auto& [id, device] : result.Devices)
            {
                (void)id;
                if (!device.HostPath.empty()) device.HostPath = winrt::to_string(Resolve(device.HostPath));
                for (auto& [offset, mapping] : device.Mappings)
                { (void)offset; mapping.HostPath = winrt::to_string(Resolve(mapping.HostPath)); }
            }
            return result;
        }
        void Grant(std::function<void(std::wstring const&)> const& grant)
        {
            Verify();
            for (auto const& file : Files) if (file.NeedsGrant) { grant(file.Probe.Path); Operations.Verify(file.Probe); }
        }
    };
}
