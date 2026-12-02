// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GpuDriverPackageExporter.h"
#include "GpuLinuxElfMetadata.h"
#include <map>
#include <optional>

namespace NanaBox::GpuDeployment
{
class LinuxDriverInventory
{
    using Path = std::filesystem::path;
    using Json = nlohmann::json;
    struct Record
    {
        std::string Package, Kind, Name, FileName;
        std::uint64_t Size = 0, Written = 0, Changed = 0;
        LinuxElfMetadata Elf;
        Json Describe() const
        {
            return {{"Package", Package}, {"SourceKind", Kind}, {"Name", Name}, {"Bytes", Size},
                {"LastWriteTime", Written}, {"ChangeTime", Changed}, {"Soname", Elf.Soname},
                {"Needed", Elf.Needed}, {"SearchPaths", Elf.SearchPaths}};
        }
    };
    Path Repository;
    unsigned Machine;
    std::vector<Record> Records;
    std::set<std::string> Packages, ScannedRoots;
    std::vector<winrt::handle> RootPins;
    Json Roots = Json::array();
    static bool Bridge(Path const &path)
    {
        auto name = Fold(winrt::to_string(path.filename().wstring()));
        return name == "libd3d12.so" || name == "libd3d12core.so" || name == "libdxcore.so";
    }
    Record Read(Path const &path, Path const &root, std::string const &package, std::string const &kind,
                bool allowOtherArchitecture = false)
    {
        auto parents = CheckpointArtifacts::PinAncestors(path);
        winrt::handle file(::CreateFileW(path.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
        if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        auto actual = DriverPackageExporter::TrustedInstalledPath(file.get());
        if (::_wcsicmp(actual.c_str(), path.lexically_normal().c_str()) ||
            !CheckpointArtifacts::Below(actual.wstring(), root.wstring()))
            throw winrt::hresult_access_denied();
        auto actualParents = CheckpointArtifacts::PinAncestors(actual);
        FILE_STANDARD_INFO standard{};
        FILE_BASIC_INFO before{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &standard, sizeof(standard)));
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &before, sizeof(before)));
        if (::GetFileType(file.get()) != FILE_TYPE_DISK || standard.Directory || standard.EndOfFile.QuadPart < 0 ||
            standard.EndOfFile.QuadPart > 2ll * 1024 * 1024 * 1024 ||
            (before.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) throw winrt::hresult_access_denied();
        Record result;
        result.Package = package; result.Kind = kind;
        result.Name = winrt::to_string(path.lexically_relative(root).generic_wstring());
        result.FileName = winrt::to_string(path.filename().wstring());
        result.Size = static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
        result.Written = static_cast<std::uint64_t>(before.LastWriteTime.QuadPart);
        result.Changed = static_cast<std::uint64_t>(before.ChangeTime.QuadPart);
        auto read = [&](std::uint64_t offset, std::size_t count) {
            LARGE_INTEGER position{}; position.QuadPart = static_cast<LONGLONG>(offset);
            winrt::check_bool(::SetFilePointerEx(file.get(), position, nullptr, FILE_BEGIN));
            std::vector<unsigned char> data(count);
            DWORD done = 0;
            if (count) winrt::check_bool(::ReadFile(file.get(), data.data(), static_cast<DWORD>(count), &done, nullptr));
            data.resize(done); return data;
        };
        if (allowOtherArchitecture && result.Size >= 20)
        {
            auto header = read(0, 20);
            if (header.size() == 20 && header[0] == 0x7f && header[1] == 'E' && header[2] == 'L' && header[3] == 'F' &&
                (header[4] != 2 || header[5] != 1 ||
                 (static_cast<unsigned>(header[18]) | (static_cast<unsigned>(header[19]) << 8)) != Machine))
                return result;
        }
        result.Elf = InspectLinuxElf(result.Size, Machine, read);
        FILE_BASIC_INFO after{};
        FILE_STANDARD_INFO remaining{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileBasicInfo, &after, sizeof(after)));
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(), FileStandardInfo, &remaining, sizeof(remaining)));
        if (before.LastWriteTime.QuadPart != after.LastWriteTime.QuadPart ||
            before.ChangeTime.QuadPart != after.ChangeTime.QuadPart ||
            before.FileAttributes != after.FileAttributes || standard.EndOfFile.QuadPart != remaining.EndOfFile.QuadPart)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        return result;
    }
    void Pin(Path const &root)
    {
        auto pins = CheckpointArtifacts::PinAncestors(root / L"inventory-root-pin");
        for (auto &pin : pins) RootPins.push_back(std::move(pin));
    }
    void Add(Record record)
    {
        if (!record.Elf.Elf) return;
        if (Records.size() >= 32768) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        Records.push_back(std::move(record));
    }
    void ScanPackage(std::string const &package)
    {
        if (!Component(package) || !Wddm::SafeComponent(winrt::to_hstring(package).c_str()))
            throw winrt::hresult_invalid_argument();
        if (!ScannedRoots.emplace(Fold(package)).second) return;
        if (ScannedRoots.size() > 64) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        auto root = Repository / winrt::to_hstring(package).c_str();
        Pin(root);
        auto start = Records.size();
        std::size_t scanned = 0;
        for (std::filesystem::recursive_directory_iterator item(root), end; item != end; ++item)
        {
            if (++scanned > 131072) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            auto attributes = ::GetFileAttributesW(item->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) winrt::throw_last_error();
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
            if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
                continue;
            }
            Add(Read(item->path(), root, package, "DriverStore"));
        }
        Roots.push_back({{"Package", package}, {"SourceKind", "DriverStore"},
            {"ElfFiles", Records.size() - start}, {"RecursiveEnumerationComplete", true}});
        Packages.emplace(package);
    }
    static bool GuestLibrary(std::string const &name)
    {
        // These are guest ABI dependencies, never imported from Windows.
        static std::set<std::string> const names = {"libc.so.6", "libm.so.6", "libdl.so.2", "libpthread.so.0",
            "librt.so.1", "libgcc_s.so.1", "libstdc++.so.6", "libresolv.so.2", "libutil.so.1", "libz.so.1",
            "libnuma.so.1", "libelf.so.1", "libdrm.so.2", "libudev.so.1", "libpciaccess.so.0", "libexpat.so.1",
            "libzstd.so.1", "libxml2.so.2", "libtinfo.so.6", "libncursesw.so.6", "libedit.so.2", "ld-linux-x86-64.so.2",
            "ld-linux-aarch64.so.1", "libwayland-client.so.0", "libwayland-server.so.0", "libxcb.so.1", "libX11.so.6"};
        return names.count(name) != 0;
    }
    static std::optional<std::pair<std::string, std::string>> DriverDependency(std::string const &name)
    {
        std::string const prefix = "/usr/lib/wsl/drivers/";
        if (name.compare(0, prefix.size(), prefix) != 0) return std::nullopt;
        auto relative = name.substr(prefix.size());
        auto separator = relative.find('/');
        if (separator == std::string::npos) throw winrt::hresult_invalid_argument();
        auto package = relative.substr(0, separator);
        auto file = relative.substr(separator + 1);
        if (!Component(package) || !Wddm::SafeComponent(winrt::to_hstring(package).c_str()) ||
            file.empty() || file.find('\\') != std::string::npos || file.find(':') != std::string::npos)
            throw winrt::hresult_invalid_argument();
        std::size_t start = 0;
        while (start < file.size())
        {
            auto end = file.find('/', start);
            auto part = file.substr(start, end == std::string::npos ? end : end - start);
            if (!Component(part) || !Wddm::SafeComponent(winrt::to_hstring(part).c_str()))
                throw winrt::hresult_invalid_argument();
            if (end == std::string::npos) break;
            start = end + 1;
            if (start == file.size()) throw winrt::hresult_invalid_argument();
        }
        return std::make_pair(package, file);
    }
    void Resolve(std::set<std::string> const &needed)
    {
        // Search only when an actual DT_NEEDED name is missing. Collect exact
        // architecture/filename-or-SONAME candidates; ambiguous roots fail.
        std::map<std::string, std::set<std::string>> matches;
        auto pin = CheckpointArtifacts::PinAncestors(Repository / L"dependency-search-pin");
        std::size_t scanned = 0;
        for (std::filesystem::recursive_directory_iterator item(Repository), end; item != end; ++item)
        {
            if (++scanned > 524288) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            auto relative = item->path().lexically_relative(Repository);
            auto first = relative.begin();
            if (first == relative.end()) continue;
            auto package = winrt::to_string(first->wstring());
            auto attributes = ::GetFileAttributesW(item->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) winrt::throw_last_error();
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
            if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
                if (ScannedRoots.count(Fold(package))) item.disable_recursion_pending();
                continue;
            }
            auto name = winrt::to_string(item->path().filename().wstring());
            if (!needed.count(name) && name.find(".so") == std::string::npos) continue;
            if (!Component(package) || !Wddm::SafeComponent(winrt::to_hstring(package).c_str())) continue;
            auto record = Read(item->path(), Repository / winrt::to_hstring(package).c_str(), package,
                               "DriverStore", true);
            if (!record.Elf.Elf) continue;
            for (auto const &dependency : needed)
                if (dependency == record.FileName || dependency == record.Elf.Soname) matches[dependency].emplace(package);
        }
        for (auto const &dependency : needed)
        {
            if (matches[dependency].size() != 1)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
                    winrt::to_hstring("Required DriverStore ELF dependency " + dependency +
                        " has " + std::to_string(matches[dependency].size()) +
                        " candidate package roots (expected exactly 1)."));
            ScanPackage(*matches[dependency].begin());
        }
    }
  public:
    LinuxDriverInventory(Path windows, unsigned machine)
        : Repository(std::move(windows) / L"System32" / L"DriverStore" / L"FileRepository"), Machine(machine) {}
    Json Collect(Json &inventory, Path const &windows, std::string const &architecture)
    {
        for (auto const &package : inventory.at("Packages")) ScanPackage(package.get<std::string>());
        // Runtime bridge files cannot prove that a selected adapter has Linux
        // userspace support. Require ELF evidence in its own installed packages.
        auto const &adapters = inventory.at("LinuxAdapterPackages");
        if (!adapters.is_array() || adapters.empty()) throw winrt::hresult_invalid_argument();
        for (auto const &adapter : adapters)
        {
            auto primary = adapter.at("PrimaryPackage").get<std::string>();
            auto service = adapter.at("ServicePackage").get<std::string>();
            if (std::none_of(Records.begin(), Records.end(), [&](auto const &record) {
                return record.Kind == "DriverStore" &&
                    (Fold(record.Package) == Fold(primary) || (!service.empty() && Fold(record.Package) == Fold(service)));
            })) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
                winrt::to_hstring("Selected GPU " + adapter.at("Device").get<std::string>() +
                    " has no Linux ELF payload in its installed DriverStore packages: " + primary +
                    (service.empty() ? std::string() : ", " + service)));
        }
        DriverPlan plan;
        plan.Package.Target = "Linux"; plan.Package.Architecture = architecture;
        plan.Roots.push_back({windows / L"System32" / L"lxss" / L"lib", "", "LinuxLibrary", "linux/lib", false, true});
        auto runtime = DriverPackageExporter::DescribeLinuxRuntimeSources(std::move(plan));
        auto inbox = windows / L"System32" / L"lxss" / L"lib";
        Pin(inbox);
        auto start = Records.size();
        for (auto const &item : std::filesystem::directory_iterator(inbox))
        {
            auto attributes = ::GetFileAttributesW(item.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) winrt::throw_last_error();
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) throw winrt::hresult_access_denied();
            if (item.is_directory() || Bridge(item.path())) continue;
            auto name = item.path().filename().wstring();
            if (name.find(L".so") == std::wstring::npos && name != L"nvidia-smi" && name != L"xpu-smi") continue;
            Add(Read(item.path(), inbox, "", "SystemInbox"));
        }
        Roots.push_back({{"Package", ""}, {"SourceKind", "SystemInbox"}, {"ElfFiles", Records.size() - start},
            {"RecursiveEnumerationComplete", false}});
        start = Records.size();
        for (auto const &root : runtime.Roots)
            if (Bridge(root.Path)) Add(Read(root.Path, root.Path.parent_path(), "", "MicrosoftBridge"));
        Roots.push_back({{"Package", ""}, {"SourceKind", "MicrosoftBridge"}, {"ElfFiles", Records.size() - start},
            {"RuntimeSource", runtime.Observations.at("LinuxRuntimeSource")}, {"Coherent", true}});
        std::set<std::string> guest;
        for (unsigned round = 0; round < 64; ++round)
        {
            std::set<std::string> provided, missing;
            std::set<std::string> absolute;
            for (auto const &record : Records)
            {
                provided.emplace(record.FileName);
                if (!record.Elf.Soname.empty()) provided.emplace(record.Elf.Soname);
            }
            for (auto const &record : Records)
                for (auto const &name : record.Elf.Needed)
                {
                    if (auto dependency = DriverDependency(name))
                    {
                        absolute.emplace(name);
                        continue;
                    }
                    if (provided.count(name)) continue;
                    if (GuestLibrary(name)) { guest.emplace(name); continue; }
                    if (!Component(name)) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                        L"A required ELF dependency uses an unsupported absolute or relative pathname.");
                    missing.emplace(name);
                }
            bool added = false;
            for (auto const &name : absolute)
            {
                auto dependency = *DriverDependency(name);
                auto before = Records.size();
                ScanPackage(dependency.first);
                added = added || Records.size() != before;
                if (std::none_of(Records.begin(), Records.end(), [&](auto const &record) {
                    return record.Kind == "DriverStore" && record.Package == dependency.first &&
                        record.Name == dependency.second;
                })) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),
                    L"An absolute DriverStore ELF dependency has no matching architecture-compatible payload.");
            }
            if (missing.empty() && !added) break;
            if (round == 63) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            if (added) continue; // Recompute before searching roots that were just added.
            if (!missing.empty()) Resolve(missing);
        }
        Json files = Json::array();
        std::sort(Records.begin(), Records.end(), [](auto const &left, auto const &right) {
            return std::tie(left.Kind, left.Package, left.Name) < std::tie(right.Kind, right.Package, right.Name);
        });
        for (auto const &record : Records) files.push_back(record.Describe());
        inventory["Packages"] = Packages;
        return {{"Version", 1}, {"InventoryTarget", "Linux"}, {"RootCount", Roots.size()},
            {"ElfCount", Records.size()}, {"Roots", Roots}, {"ElfFiles", files},
            {"GuestSystemDependencies", guest}, {"GuestSystemDependenciesVerified", false},
            {"DeclaredDriverDependenciesResolved", true}, {"DynamicLoadDependencyClosureVerified", false},
            {"GpuWorkloadTested", false}, {"RuntimeSource", runtime.Observations.at("LinuxRuntimeSource")}};
    }
};
}
