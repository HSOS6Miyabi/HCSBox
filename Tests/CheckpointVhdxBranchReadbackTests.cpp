// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Elevated, isolated VHDX data-copy test. It creates only a caller-supplied
// uniquely named test directory and uses the production standalone-copy helper.
#define INITGUID
#include <Windows.h>
#include <virtdisk.h>
#include "CheckpointDisk.h"
#include "CheckpointDiskConsolidation.h"
#include <array>
#include <bcrypt.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "virtdisk.lib")

namespace
{
    std::wstring CurrentStep;

    template<class F> struct ScopeExit final
    {
        F Action;
        ~ScopeExit() { Action(); }
    };
    template<class F> ScopeExit(F) -> ScopeExit<F>;

    constexpr std::uint64_t DiskBytes = 64ull * 1024 * 1024;
    constexpr std::uint64_t ParentSector = 2048;
    constexpr std::uint64_t ChildSector = 4096;
    constexpr std::uint64_t SiblingSector = 6144;

    void Require(bool condition, char const* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    std::wstring Absolute(std::wstring const& path)
    {
        DWORD needed = ::GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (!needed) winrt::throw_last_error();
        std::wstring result(needed, L'\0');
        DWORD written = ::GetFullPathNameW(path.c_str(), needed, result.data(), nullptr);
        if (!written) winrt::throw_last_error();
        if (written >= needed) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
        result.resize(written);
        return result;
    }

    std::array<BYTE, 512> Pattern(BYTE seed)
    {
        std::array<BYTE, 512> data{};
        for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<BYTE>(seed + i * 17);
        return data;
    }

    std::string Hash(std::array<BYTE, 512> const& data)
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        winrt::check_nt(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
        ScopeExit closeAlgorithm{[&] { ::BCryptCloseAlgorithmProvider(algorithm, 0); }};
        DWORD objectBytes = 0, hashBytes = 0, returned = 0;
        winrt::check_nt(::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PUCHAR>(&objectBytes), sizeof(objectBytes), &returned, 0));
        winrt::check_nt(::BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
            reinterpret_cast<PUCHAR>(&hashBytes), sizeof(hashBytes), &returned, 0));
        std::vector<UCHAR> object(objectBytes);
        std::vector<UCHAR> digest(hashBytes);
        winrt::check_nt(::BCryptCreateHash(algorithm, &hash, object.data(), objectBytes, nullptr, 0, 0));
        ScopeExit closeHash{[&] { ::BCryptDestroyHash(hash); }};
        winrt::check_nt(::BCryptHashData(hash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0));
        winrt::check_nt(::BCryptFinishHash(hash, digest.data(), hashBytes, 0));
        constexpr char digits[] = "0123456789abcdef";
        std::string result;
        result.reserve(hashBytes * 2);
        for (auto value : digest) { result += digits[value >> 4]; result += digits[value & 15]; }
        return result;
    }

    std::string GuidString(winrt::guid const& value)
    {
        wchar_t text[40]{};
        if (!::StringFromGUID2(value, text, static_cast<int>(std::size(text))))
            throw winrt::hresult_error(E_FAIL, L"Could not format a VHDX identifier.");
        return winrt::to_string(text);
    }

    void CreateDynamicVhdx(std::wstring const& path)
    {
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
        CREATE_VIRTUAL_DISK_PARAMETERS parameters{};
        parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
        parameters.Version2.MaximumSize = DiskBytes;
        parameters.Version2.SectorSizeInBytes = 512;
        HANDLE raw = nullptr;
        DWORD status = ::CreateVirtualDisk(&type, path.c_str(), VIRTUAL_DISK_ACCESS_NONE, nullptr,
            CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &parameters, nullptr, &raw);
        winrt::check_hresult(HRESULT_FROM_WIN32(status));
        winrt::handle disk(raw);
    }

    class AttachedDisk final
    {
        winrt::handle m_disk;
        winrt::handle m_raw;
        bool m_attached = false;
    public:
        explicit AttachedDisk(std::wstring const& path, bool writable)
        {
            CurrentStep = L"OpenVirtualDisk";
            VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
            OPEN_VIRTUAL_DISK_PARAMETERS open{};
            open.Version = OPEN_VIRTUAL_DISK_VERSION_1;
            open.Version1.RWDepth = writable ? OPEN_VIRTUAL_DISK_RW_DEPTH_DEFAULT : 0;
            HANDLE disk = nullptr;
            auto access = writable ? VIRTUAL_DISK_ACCESS_ATTACH_RW : VIRTUAL_DISK_ACCESS_ATTACH_RO;
            access |= VIRTUAL_DISK_ACCESS_GET_INFO;
            DWORD status = ::OpenVirtualDisk(&type, path.c_str(), access,
                OPEN_VIRTUAL_DISK_FLAG_NONE, &open, &disk);
            winrt::check_hresult(HRESULT_FROM_WIN32(status));
            m_disk.attach(disk);
            CurrentStep = L"AttachVirtualDisk";
            ATTACH_VIRTUAL_DISK_PARAMETERS parameters{};
            parameters.Version = ATTACH_VIRTUAL_DISK_VERSION_1;
            auto flags = ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER;
            if (!writable) flags = static_cast<ATTACH_VIRTUAL_DISK_FLAG>(flags | ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY);
            status = ::AttachVirtualDisk(m_disk.get(), nullptr, flags, 0, &parameters, nullptr);
            winrt::check_hresult(HRESULT_FROM_WIN32(status));
            m_attached = true;

            CurrentStep = L"GetVirtualDiskPhysicalPath size";
            ULONG bytes = 0;
            status = ::GetVirtualDiskPhysicalPath(m_disk.get(), &bytes, nullptr);
            if (status != ERROR_INSUFFICIENT_BUFFER) winrt::check_hresult(HRESULT_FROM_WIN32(status));
            Require(bytes >= sizeof(wchar_t) && bytes <= 32768 * sizeof(wchar_t), "physical disk path length is invalid");
            std::vector<wchar_t> physical(bytes / sizeof(wchar_t) + 1, L'\0');
            ULONG capacity = static_cast<ULONG>(physical.size() * sizeof(wchar_t));
            CurrentStep = L"GetVirtualDiskPhysicalPath";
            winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskPhysicalPath(m_disk.get(), &capacity, physical.data())));
            CurrentStep = L"Open physical drive handle";
            m_raw.attach(::CreateFileW(physical.data(), writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!m_raw) winrt::throw_last_error();
        }
        AttachedDisk(AttachedDisk const&) = delete;
        AttachedDisk& operator=(AttachedDisk const&) = delete;
        ~AttachedDisk() { try { Detach(); } catch (...) {} }
        void Detach()
        {
            CurrentStep = L"Close physical drive handle";
            if (m_raw) m_raw.close();
            if (m_attached)
            {
                CurrentStep = L"DetachVirtualDisk";
                DWORD status = ::DetachVirtualDisk(m_disk.get(), DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
                winrt::check_hresult(HRESULT_FROM_WIN32(status));
                m_attached = false;
            }
            if (m_disk) m_disk.close();
        }
        std::array<BYTE, 512> Read(std::uint64_t sector)
        {
            CurrentStep = L"SetFilePointerEx read";
            LARGE_INTEGER offset{}; offset.QuadPart = sector * 512;
            winrt::check_bool(::SetFilePointerEx(m_raw.get(), offset, nullptr, FILE_BEGIN));
            CurrentStep = L"ReadFile sector";
            std::array<BYTE, 512> result{}; DWORD count = 0;
            winrt::check_bool(::ReadFile(m_raw.get(), result.data(), static_cast<DWORD>(result.size()), &count, nullptr));
            Require(count == result.size(), "short raw-sector read");
            return result;
        }
        void Write(std::uint64_t sector, std::array<BYTE, 512> const& value)
        {
            CurrentStep = L"SetFilePointerEx write";
            LARGE_INTEGER offset{}; offset.QuadPart = sector * 512;
            winrt::check_bool(::SetFilePointerEx(m_raw.get(), offset, nullptr, FILE_BEGIN));
            CurrentStep = L"WriteFile sector";
            DWORD count = 0;
            winrt::check_bool(::WriteFile(m_raw.get(), value.data(), static_cast<DWORD>(value.size()), &count, nullptr));
            Require(count == value.size(), "short raw-sector write");
            CurrentStep = L"FlushFileBuffers sector";
            winrt::check_bool(::FlushFileBuffers(m_raw.get()));
        }
    };

    void DeleteOwnedFiles(std::wstring const& root, std::vector<std::wstring> const& names)
    {
        for (auto const& name : names)
        {
            auto path = root + L"\\" + name;
            if (!::DeleteFileW(path.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND)
                winrt::throw_last_error();
        }
        if (!::RemoveDirectoryW(root.c_str()) && ::GetLastError() != ERROR_PATH_NOT_FOUND)
            winrt::throw_last_error();
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wstring_view(argv[1]) == L"--create-vhdx")
    {
        try { CreateDynamicVhdx(argv[2]); return ERROR_SUCCESS; }
        catch (winrt::hresult_error const& error)
        { std::wcerr << L"CREATE HRESULT=0x" << std::hex << static_cast<unsigned long>(error.code()) << L" message=" << error.message() << L"\n"; return ERROR_GEN_FAILURE; }
    }
    if ((argc == 5 && (std::wstring_view(argv[1]) == L"--write-marker" || std::wstring_view(argv[1]) == L"--verify-marker")) ||
        (argc == 4 && std::wstring_view(argv[1]) == L"--verify-zero"))
    {
        try
        {
            wchar_t* end = nullptr;
            auto sector = std::wcstoull(argv[3], &end, 10);
            if (!end || *end) throw std::invalid_argument("invalid marker sector");
            auto expected = std::array<BYTE, 512>{};
            if (std::wstring_view(argv[1]) != L"--verify-zero")
            {
                end = nullptr; auto seed = std::wcstoul(argv[4], &end, 10);
                if (!end || *end || seed > 255) throw std::invalid_argument("invalid marker seed");
                expected = Pattern(static_cast<BYTE>(seed));
            }
            if (std::wstring_view(argv[1]) == L"--write-marker")
            {
                AttachedDisk disk(argv[2], true); disk.Write(sector, expected);
            }
            else
            {
                AttachedDisk disk(argv[2], false);
                if (disk.Read(sector) != expected) throw std::runtime_error("marker data did not match");
            }
            std::cout << "PASS sector=" << sector << " sha256=" << Hash(expected) << "\n";
            return ERROR_SUCCESS;
        }
        catch (winrt::hresult_error const& error)
        { std::wcerr << L"MARKER HRESULT=0x" << std::hex << static_cast<unsigned long>(error.code()) << L" message=" << error.message() << L"\n"; return ERROR_GEN_FAILURE; }
        catch (std::exception const& error) { std::cerr << "MARKER " << error.what() << "\n"; return ERROR_INVALID_PARAMETER; }
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"--inspect")
    {
        try
        {
            auto child = NanaBox::QueryCheckpointDisk(argv[2]);
            auto childDisk = NanaBox::CheckpointConsolidation::Open(argv[2]);
            auto parentPath = NanaBox::CheckpointConsolidation::Parent(childDisk.get());
            auto parent = NanaBox::QueryCheckpointDisk(parentPath);
            auto parentId = winrt::guid(NanaBox::CheckpointConsolidation::Information(
                childDisk.get(), GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            std::cout << "child.backing=" << child.BackingIdentity << "\nchild.id=" << GuidString(child.Identifier)
                << "\nchild.virtualSize=" << child.VirtualSize << "\nchild.storageType=" << child.StorageType
                << "\nchild.sectorSize=" << child.SectorSize << "\nchild.parentId=" << GuidString(parentId)
                << "\nparent.backing=" << parent.BackingIdentity << "\nparent.id=" << GuidString(parent.Identifier)
                << "\nparent.virtualSize=" << parent.VirtualSize << "\nparent.storageType=" << parent.StorageType
                << "\nparent.sectorSize=" << parent.SectorSize << "\n";
            return ERROR_SUCCESS;
        }
        catch (winrt::hresult_error const& error)
        {
            std::cerr << "INSPECT HRESULT=0x" << std::hex << static_cast<unsigned long>(error.code())
                << " message=" << winrt::to_string(error.message()) << "\n";
            return ERROR_GEN_FAILURE;
        }
    }
    if (argc != 2) { std::wcerr << L"usage: CheckpointVhdxBranchReadbackTests <unique-test-root>\n"; return ERROR_INVALID_PARAMETER; }
    std::wstring stage = L"Validate test root";
    std::wstring root;
    bool succeeded = false;
    std::vector<std::wstring> ownedFiles{L"parent.vhdx", L"child.vhdx", L"external-sibling.vhdx", L"standalone.vhdx"};
    try
    {
        root = Absolute(argv[1]);
        auto name = std::filesystem::path(root).filename().wstring();
        Require(name.rfind(L"NanaBox-CheckpointVhdxBranch-", 0) == 0, "test root must use the NanaBox checkpoint test prefix");
        auto parent = root + L"\\parent.vhdx";
        auto child = root + L"\\child.vhdx";
        auto sibling = root + L"\\external-sibling.vhdx";
        auto standalone = root + L"\\standalone.vhdx";
        if (!::CreateDirectoryW(root.c_str(), nullptr)) winrt::throw_last_error();

        stage = L"Create dynamic VHDX parent";
        CreateDynamicVhdx(parent);
        auto parentBefore = NanaBox::QueryCheckpointDisk(parent);
        auto parentData = Pattern(0x29), childData = Pattern(0x73), siblingData = Pattern(0xB1);
        stage = L"Write and flush parent marker sector";
        { AttachedDisk disk(parent, true); disk.Write(ParentSector, parentData); }

        stage = L"Create production differencing child";
        auto childInfo = NanaBox::CreateCheckpointDiskChild(parent, child);
        stage = L"Write and flush child marker sector";
        {
            AttachedDisk disk(child, true);
            Require(disk.Read(ParentSector) == parentData, "child did not inherit parent marker data");
            disk.Write(ChildSector, childData);
        }

        stage = L"Create external sibling branch";
        auto siblingInfo = NanaBox::CreateCheckpointDiskChild(parent, sibling);
        stage = L"Write and flush external sibling marker sector";
        {
            AttachedDisk disk(sibling, true);
            Require(disk.Read(ParentSector) == parentData, "sibling did not inherit parent marker data");
            disk.Write(SiblingSector, siblingData);
        }
        auto siblingParent = NanaBox::CheckpointConsolidation::Parent(
            NanaBox::CheckpointConsolidation::Open(sibling).get());
        Require(::_wcsicmp(Absolute(siblingParent).c_str(), Absolute(parent).c_str()) == 0,
            "external sibling parent locator changed before copy");

        stage = L"Copy child chain through production standalone helper";
        // RW attachment can update provider metadata. Capture the exact source
        // and parent identities only after all test-sector writes are flushed.
        parentBefore = NanaBox::QueryCheckpointDisk(parent);
        childInfo = NanaBox::QueryCheckpointDisk(child);
        siblingInfo = NanaBox::QueryCheckpointDisk(sibling);
        auto childDisk = NanaBox::CheckpointConsolidation::Open(child);
        auto resolvedParentPath = NanaBox::CheckpointConsolidation::Parent(childDisk.get());
        auto resolvedParent = NanaBox::QueryCheckpointDisk(resolvedParentPath);
        auto resolvedParentId = winrt::guid(NanaBox::CheckpointConsolidation::Information(
            childDisk.get(), GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
        std::cout << "ExpectedChild.backing=" << childInfo.BackingIdentity << "\nExpectedChild.id=" << GuidString(childInfo.Identifier)
            << "\nExpectedChild.virtualSize=" << childInfo.VirtualSize << "\nExpectedChild.storageType=" << childInfo.StorageType
            << "\nExpectedChild.sectorSize=" << childInfo.SectorSize << "\nChild.parentId=" << GuidString(resolvedParentId)
            << "\nResolvedParent.backing=" << resolvedParent.BackingIdentity << "\nResolvedParent.id=" << GuidString(resolvedParent.Identifier)
            << "\nResolvedParent.virtualSize=" << resolvedParent.VirtualSize << "\nResolvedParent.storageType=" << resolvedParent.StorageType
            << "\nResolvedParent.sectorSize=" << resolvedParent.SectorSize << "\n";
        auto copiedInfo = NanaBox::CheckpointConsolidation::CreateStandalone(child, standalone, childInfo);
        Require(copiedInfo.BackingIdentity != childInfo.BackingIdentity &&
            copiedInfo.BackingIdentity != parentBefore.BackingIdentity &&
            copiedInfo.VirtualSize == DiskBytes && copiedInfo.StorageType == VIRTUAL_STORAGE_TYPE_DEVICE_VHDX,
            "production helper did not create a distinct standalone VHDX");

        stage = L"Read back standalone disk sectors";
        {
            AttachedDisk disk(standalone, false);
            Require(disk.Read(ParentSector) == parentData, "standalone copy lost parent marker data");
            Require(disk.Read(ChildSector) == childData, "standalone copy lost child marker data");
            Require(disk.Read(SiblingSector) == std::array<BYTE, 512>{}, "standalone copy imported external sibling data");
        }

        stage = L"Verify original parent and external sibling remain unchanged";
        {
            AttachedDisk disk(parent, false);
            Require(disk.Read(ParentSector) == parentData, "parent marker changed during standalone copy");
            Require(disk.Read(ChildSector) == std::array<BYTE, 512>{}, "child marker leaked into parent");
            Require(disk.Read(SiblingSector) == std::array<BYTE, 512>{}, "sibling marker leaked into parent");
        }
        {
            AttachedDisk disk(sibling, false);
            Require(disk.Read(ParentSector) == parentData, "external sibling lost inherited parent data");
            Require(disk.Read(SiblingSector) == siblingData, "external sibling lost its own marker data");
            Require(disk.Read(ChildSector) == std::array<BYTE, 512>{}, "external sibling contains the selected child marker");
        }
        auto parentAfter = NanaBox::QueryCheckpointDisk(parent);
        auto siblingAfter = NanaBox::QueryCheckpointDisk(sibling);
        Require(parentAfter.Identifier == parentBefore.Identifier && parentAfter.BackingIdentity == parentBefore.BackingIdentity &&
            parentAfter.VirtualSize == parentBefore.VirtualSize && siblingAfter.Identifier == siblingInfo.Identifier &&
            siblingAfter.BackingIdentity == siblingInfo.BackingIdentity, "source branch backing identities changed");
        stage = L"Verify SHA-256 markers";
        auto parentHash = Hash(parentData), childHash = Hash(childData), siblingHash = Hash(siblingData);
        std::cout << "PASS: standalone VHDX preserves selected-chain readback and external branch\n"
            << "ParentSectorSha256=" << parentHash << "\nChildSectorSha256=" << childHash
            << "\nExternalSiblingSectorSha256=" << siblingHash << "\n";
        succeeded = true;
    }
    catch (winrt::hresult_error const& error)
    {
        std::wcerr << L"FAIL stage=" << stage << L" operation=" << CurrentStep << L" HRESULT=0x" << std::hex
            << static_cast<unsigned long>(error.code()) << L" message=" << error.message() << L"\n";
    }
    catch (std::exception const& error)
    {
        std::string narrowStage;
        for (auto character : stage) narrowStage.push_back(static_cast<char>(character));
        std::cerr << "FAIL stage=" << narrowStage << " reason=" << error.what() << "\n";
    }
    catch (...)
    {
        std::wcerr << L"FAIL stage=" << stage << L" unexpected exception\n";
    }
    if (succeeded)
    {
        try { DeleteOwnedFiles(root, ownedFiles); }
        catch (winrt::hresult_error const& error)
        {
            std::wcerr << L"FAIL cleanup HRESULT=0x" << std::hex << static_cast<unsigned long>(error.code()) << L"\n";
            return ERROR_GEN_FAILURE;
        }
    }
    else if (!root.empty())
        std::wcerr << L"Owned VHDX fixture retained for diagnosis; cleanup is limited to " << root << L"\n";
    return succeeded ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
}
