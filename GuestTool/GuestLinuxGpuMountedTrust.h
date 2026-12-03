// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <nlohmann/json.hpp>
#include <sys/file.h>
#include <cerrno>
#include <cstdint>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace NanaBox::GuestLinux::GpuLibraries
{
// This narrowly scoped exception trusts the Plan9 manager's private ledger and
// current kernel mount identity, never the synthetic 9p permission bits alone.
class ManagedReadOnlyLibrary
{
    int Lock = -1;
    struct Mount { std::string Id, Target, Source, Type, SuperOptions; bool ReadOnly = false; };
    static std::string Read(int fd, std::size_t limit)
    {
        std::string text; char buffer[4096];
        for (;;)
        {
            auto count = ::read(fd, buffer, sizeof(buffer));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0 || text.size() + static_cast<std::size_t>(count) > limit) return {};
            if (!count) return text;
            text.append(buffer, static_cast<std::size_t>(count));
        }
    }
    static bool ProtectedDirectory(char const *path, bool privateDirectory = false)
    {
        struct stat st{};
        return !::lstat(path, &st) && S_ISDIR(st.st_mode) && st.st_uid == 0 &&
            !(st.st_mode & (privateDirectory ? 0077 : 0022));
    }
    static std::string Unescape(std::string const &text)
    {
        std::string result;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\\' && i + 3 < text.size() &&
                text[i+1] >= '0' && text[i+1] <= '7' && text[i+2] >= '0' && text[i+2] <= '7' &&
                text[i+3] >= '0' && text[i+3] <= '7')
            { result += char((text[i+1]-'0')*64+(text[i+2]-'0')*8+text[i+3]-'0'); i += 3; }
            else result += text[i];
        }
        return result;
    }
public:
    ManagedReadOnlyLibrary() = default;
    ManagedReadOnlyLibrary(ManagedReadOnlyLibrary const &) = delete;
    ManagedReadOnlyLibrary &operator=(ManagedReadOnlyLibrary const &) = delete;
    ~ManagedReadOnlyLibrary() { if (Lock >= 0) ::close(Lock); }
    bool Verify(std::filesystem::path const &resolved, int descriptor, std::string &reason)
    {
        using Json = nlohmann::json;
        try
        {
            // No arbitrary 0777 directories or user-selected shares enter this exception.
            if (resolved.parent_path() != "/usr/lib/wsl/lib") return false;
            for (auto path : {"/", "/run", "/usr", "/usr/lib", "/usr/lib/wsl"})
                if (!ProtectedDirectory(path)) return false;
            if (!ProtectedDirectory("/run/nanabox-plan9", true)) return false;
            Lock = ::open("/run/nanabox-plan9/lock", O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
            struct stat lockInfo{};
            if (Lock < 0 || ::fstat(Lock, &lockInfo) || !S_ISREG(lockInfo.st_mode) ||
                lockInfo.st_uid || (lockInfo.st_mode & 0077) || ::flock(Lock, LOCK_SH|LOCK_NB)) return false;
            int stateFd = ::open("/run/nanabox-plan9/state.json", O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
            if (stateFd < 0) return false;
            struct Close { int Fd; ~Close() { ::close(Fd); } } closeState{stateFd};
            struct stat stateInfo{};
            if (::fstat(stateFd, &stateInfo) || !S_ISREG(stateInfo.st_mode) || stateInfo.st_uid ||
                (stateInfo.st_mode & 0077)) return false;
            auto state = Json::parse(Read(stateFd, 1024 * 1024));
            int tableFd = ::open("/proc/self/mountinfo", O_RDONLY|O_CLOEXEC);
            if (tableFd < 0) return false;
            Close closeTable{tableFd}; std::istringstream table(Read(tableFd, 4 * 1024 * 1024));
            std::vector<Mount> mounts; std::string line;
            while (std::getline(table, line))
            {
                auto separator = line.find(" - "); if (separator == line.npos) return false;
                std::istringstream left(line.substr(0, separator)), right(line.substr(separator + 3));
                Mount row; std::string parent, device, root, options;
                if (!(left >> row.Id >> parent >> device >> root >> row.Target >> options) ||
                    !(right >> row.Type >> row.Source >> row.SuperOptions)) return false;
                row.Target = Unescape(row.Target); row.Source = Unescape(row.Source);
                row.ReadOnly = ("," + options + ",").find(",ro,") != std::string::npos;
                mounts.push_back(std::move(row));
            }
            auto exact = [&](std::string const &target, std::string const &id, std::string const &source) {
                unsigned count = 0; bool matched = false;
                for (auto const &row : mounts) if (row.Target == target)
                { ++count; matched = row.Id == id && row.Source == source && row.Type == "9p" && row.ReadOnly; }
                return count == 1 && matched;
            };
            auto share = [&](char const *name, char const *target) -> std::string {
                auto const &record = state.at("Mounted").at(name);
                auto const &item = record.at("Share");
                for (auto const &suppressed : state.at("Suppressed")) if (suppressed == name) return {};
                if (item.at("Name") != name || item.at("Port") != 50001 || item.at("ReadOnly") != true ||
                    record.at("Target") != target || state.at("Shares").at(name) != item ||
                    !record.at("Id").is_number_unsigned()) return {};
                auto id = std::to_string(record.at("Id").get<std::uint64_t>());
                return exact(target, id, std::string("nanabox-9p:50001:") + name) ? id : std::string();
            };
            std::string expectedId;
            auto const &overlay = state.value("GpuLibraryOverlay", Json::object());
            if (!overlay.empty())
            {
                // Match the WSL packaged:inbox read-only union and its exact lower mounts.
                auto base = share("NanaBox.HostLxssLib", "/usr/lib/wsl/lib-inbox");
                if (base.empty() || !overlay.at("Id").is_number_unsigned() ||
                    !overlay.at("BaseMountId").is_number_unsigned() ||
                    std::to_string(overlay.at("BaseMountId").get<std::uint64_t>()) != base ||
                    overlay.at("Source") != "overlay" || overlay.at("Target") != "/usr/lib/wsl/lib") return false;
                struct stat mountNamespace{};
                if (::stat("/proc/self/ns/mnt", &mountNamespace)) return false;
                int bootFd = ::open("/proc/sys/kernel/random/boot_id", O_RDONLY|O_CLOEXEC);
                if (bootFd < 0) return false;
                Close closeBoot{bootFd}; auto boot = Read(bootFd, 256);
                Json namespaceIdentity = {{"BootId", boot},
                    {"Device", static_cast<std::uint64_t>(mountNamespace.st_dev)},
                    {"Inode", static_cast<std::uint64_t>(mountNamespace.st_ino)}};
                if (boot.empty() || overlay.at("Namespace") != namespaceIdentity) return false;
                std::string lower;
                auto const &directories = overlay.at("LowerDirectories");
                if (directories == Json::array({"/usr/lib/wsl/lib-packaged", "/usr/lib/wsl/lib-inbox"}))
                {
                    auto packaged = share("NanaBox.HostWslBridge", "/usr/lib/wsl/lib-packaged");
                    if (packaged.empty() || !overlay.at("PackagedMountId").is_number_unsigned() ||
                        std::to_string(overlay.at("PackagedMountId").get<std::uint64_t>()) != packaged) return false;
                    lower = "/usr/lib/wsl/lib-packaged:/usr/lib/wsl/lib-inbox";
                }
                else if (directories == Json::array({"/usr/lib/wsl/lib-inbox"}) && overlay.at("PackagedMountId").is_null())
                    lower = "/usr/lib/wsl/lib-inbox";
                else return false;
                expectedId = std::to_string(overlay.at("Id").get<std::uint64_t>());
                unsigned count = 0; bool matches = false;
                for (auto const &row : mounts) if (row.Target == "/usr/lib/wsl/lib")
                {
                    ++count;
                    bool lowerMatches = false, writableLayer = false;
                    std::istringstream options(row.SuperOptions); std::string option;
                    while (std::getline(options, option, ','))
                    {
                        if (option.rfind("lowerdir=", 0) == 0) lowerMatches = Unescape(option.substr(9)) == lower;
                        if (option.rfind("upperdir=", 0) == 0 || option.rfind("workdir=", 0) == 0) writableLayer = true;
                    }
                    matches = row.Id == expectedId && row.Type == "overlay" && row.Source == "overlay" &&
                        row.ReadOnly && lowerMatches && !writableLayer;
                }
                if (count != 1 || !matches) return false;
                reason = "Root-private Plan9 ledger, exact read-only overlay lineage and lower-share mount identities";
            }
            else
            {
                // Legacy persisted direct mount and three-file bridge bind layout.
                auto base = share("NanaBox.HostLxssLib", "/usr/lib/wsl/lib");
                if (base.empty()) return false;
                expectedId = base;
                auto filename = resolved.filename().string();
                bool bridgeName = filename == "libd3d12.so" || filename == "libd3d12core.so" || filename == "libdxcore.so";
                auto const &overlays = state.value("BridgeOverlays", Json::object());
                if (overlays.contains(filename))
                {
                    if (!bridgeName || share("NanaBox.HostWslBridge", "/usr/lib/wsl/bridge").empty()) return false;
                    auto const &record = overlays.at(filename);
                    if (!record.at("Id").is_number_unsigned() || record.at("Source") != "nanabox-9p:50001:NanaBox.HostWslBridge") return false;
                    expectedId = std::to_string(record.at("Id").get<std::uint64_t>());
                    if (!exact(resolved.string(), expectedId, "nanabox-9p:50001:NanaBox.HostWslBridge")) return false;
                }
                reason = "Root-private Plan9 ledger, exact built-in share and read-only 9p mount identity";
            }
            // Reject unrecorded file mounts over either layout.
            for (auto const &row : mounts)
                if (row.Target == resolved.string() && row.Id != expectedId) return false;
            auto fdInfoPath = std::string("/proc/self/fdinfo/") + std::to_string(descriptor);
            int infoFd = ::open(fdInfoPath.c_str(), O_RDONLY|O_CLOEXEC);
            if (infoFd < 0) return false;
            Close closeInfo{infoFd}; std::istringstream info(Read(infoFd, 65536));
            std::string key, id; bool sameMount = false;
            while (std::getline(info, line))
            { std::istringstream field(line); if (field >> key >> id && key == "mnt_id:") sameMount = id == expectedId; }
            if (!sameMount) return false;
            struct stat opened{}, current{};
            if (::fstat(descriptor, &opened) || ::lstat(resolved.c_str(), &current) || !S_ISREG(opened.st_mode) ||
                opened.st_dev != current.st_dev || opened.st_ino != current.st_ino) return false;
            reason += "; opened-fd mount identity and device/inode verified";
            return true;
        }
        catch (std::exception const &) { return false; }
    }
};
}
#endif
