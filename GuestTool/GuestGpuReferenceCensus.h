// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GuestLinuxServiceIdentity.h"
#include <cerrno>
#include <chrono>
#include <algorithm>
#include <dirent.h>
#include <limits>
#include <linux/capability.h>
#include <linux/kcmp.h>
#include <map>
#include <set>
#include <sstream>
#include <cstdint>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <tuple>
#include <vector>

namespace NanaBox::GpuDeployment
{
struct GpuFileIdentity
{
    std::uint64_t Device = 0, Inode = 0;
    bool operator<(GpuFileIdentity const &other) const
    {
        return std::tie(Device, Inode) < std::tie(other.Device, other.Inode);
    }
    static GpuFileIdentity From(struct stat const &value)
    {
        return {static_cast<std::uint64_t>(value.st_dev), static_cast<std::uint64_t>(value.st_ino)};
    }
};
struct GpuReferenceReport
{
    bool Complete = true;
    std::uint64_t Processes = 0, Tasks = 0, MappedReferences = 0, DescriptorReferences = 0, DirectoryReferences = 0;
    std::vector<std::string> Reasons;
    void Retain(char const *reason)
    {
        Complete = false;
        if (Reasons.size() < 16 && std::find(Reasons.begin(), Reasons.end(), reason) == Reasons.end())
            Reasons.emplace_back(reason);
    }
    bool Unreferenced() const
    {
        return Complete && !MappedReferences && !DescriptorReferences && !DirectoryReferences;
    }
    nlohmann::json Describe() const
    {
        return {{"CompleteForObservedPidNamespace", Complete},
                {"UnreferencedInObservedSnapshot", Unreferenced()},
                {"ProcessesObserved", Processes},
                {"TasksObserved", Tasks},
                {"MappedReferences", MappedReferences},
                {"OpenDescriptorReferences", DescriptorReferences},
                {"DirectoryReferences", DirectoryReferences},
                {"IncompleteReasons", Reasons},
                {"OtherNamespacesProvedAbsent", false},
                {"FutureUnregisteredConsumersProvedAbsent", false}};
    }
};
class GpuReferenceCensus
{
    friend struct GpuReferenceCensusTestAccess;
    using Descriptor = GuestLinux::ServiceIdentity::Descriptor;
    using Clock = std::chrono::steady_clock;
    std::set<GpuFileIdentity> Files;
    std::set<int> OwnPins;
    GpuReferenceReport Report;
    Clock::time_point Deadline = Clock::now() + std::chrono::seconds(3);
    pid_t OwnTask = static_cast<pid_t>(::syscall(SYS_gettid));
    static bool Number(std::string const &value)
    {
        return !value.empty() && value.size() <= 10 && value.find_first_not_of("0123456789") == value.npos;
    }
    bool Budget()
    {
        if (Clock::now() < Deadline)
            return true;
        Report.Retain("ReferenceCensusDeadline");
        return false;
    }
    static std::vector<pid_t> Numbers(int directory)
    {
        int copied = ::openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (copied < 0)
            throw std::runtime_error("Cannot enumerate guest reference storage");
        DIR *raw = ::fdopendir(copied);
        if (!raw)
        {
            ::close(copied);
            throw std::runtime_error("Cannot enumerate guest reference storage");
        }
        struct Close
        {
            DIR *Value;
            ~Close()
            {
                ::closedir(Value);
            }
        } close{raw};
        std::vector<pid_t> result;
        errno = 0;
        while (auto entry = ::readdir(raw))
        {
            std::string name = entry->d_name;
            if (!Number(name))
                continue;
            auto value = std::stoull(name);
            if (value > static_cast<std::uint64_t>((std::numeric_limits<pid_t>::max)()))
                throw std::runtime_error("Guest process identifiers exceed the supported bound");
            if (result.size() >= 65536)
                throw std::runtime_error("Guest reference inventory exceeds its bound");
            result.push_back(static_cast<pid_t>(value));
        }
        if (errno)
            throw std::runtime_error("Guest reference enumeration is incomplete");
        std::sort(result.begin(),result.end());
        return result;
    }
    bool Target(struct stat const &information) const
    {
        return Files.count(GpuFileIdentity::From(information)) != 0;
    }
    void Link(int process, char const *name)
    {
        struct stat information
        {
        };
        if (::fstatat(process, name, &information, 0) == 0)
        {
            if (Target(information))
                ++Report.DirectoryReferences;
        }
        else if (errno != ENOENT && errno != ESRCH)
            Report.Retain("ProcessDirectoryIdentityUnavailable");
    }
    void Maps(int process)
    {
        auto text = GuestLinux::ServiceIdentity::ReadAt(process, "maps", 4 * 1024 * 1024);
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line))
        {
            if (!Budget())
                return;
            std::istringstream columns(line);
            std::string range, permissions, offset, device, inode;
            if (!(columns >> range >> permissions >> offset >> device >> inode))
                throw std::runtime_error("Guest memory-map observation is incomplete");
            auto separator = device.find(':');
            if (separator == device.npos || device.size() > 32 || inode.empty() || inode.size() > 20 ||
                inode.find_first_not_of("0123456789") != inode.npos)
                throw std::runtime_error("Invalid guest mapping identity");
            auto majorText = device.substr(0, separator), minorText = device.substr(separator + 1);
            if (majorText.empty() || minorText.empty() ||
                majorText.find_first_not_of("0123456789abcdefABCDEF") != majorText.npos ||
                minorText.find_first_not_of("0123456789abcdefABCDEF") != minorText.npos)
                throw std::runtime_error("Invalid guest mapping device identity");
            auto majorValue = std::stoull(majorText, nullptr, 16), minorValue = std::stoull(minorText, nullptr, 16),
                 inodeValue = std::stoull(inode);
            if (majorValue > UINT32_MAX || minorValue > UINT32_MAX)
                throw std::runtime_error("Guest mapping device identity exceeds its bound");
            auto native = makedev(static_cast<unsigned>(majorValue), static_cast<unsigned>(minorValue));
            if (Files.count({static_cast<std::uint64_t>(native), inodeValue}))
                ++Report.MappedReferences;
        }
    }
    void Task(int task, pid_t tid, pid_t processId)
    {
        if (!Budget())
            return;
        ++Report.Tasks;
        Link(task, "cwd");
        Link(task, "root");
        Link(task, "exe");
        Descriptor descriptors(::openat(task, "fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (descriptors.Value < 0)
        {
            if (errno != ENOENT && errno != ESRCH)
                Report.Retain("ProcessDescriptorInventoryUnavailable");
            return;
        }
        bool sharedInspectionTable = tid == OwnTask;
        if (processId == ::getpid() && !sharedInspectionTable)
        {
            // Threads normally share the daemon's descriptor table. Ignore
            // inspection pins only after proving that table is the same;
            // an unshared task may use the same number for a real consumer.
            auto comparison = ::syscall(SYS_kcmp, OwnTask, tid, KCMP_FILES, 0, 0);
            sharedInspectionTable = comparison == 0;
            if (comparison < 0)
                Report.Retain("InspectionDescriptorTableIdentityUnavailable");
        }
        for (auto number : Numbers(descriptors.Value))
        {
            if (!Budget())
                return;
            if (sharedInspectionTable && OwnPins.count(static_cast<int>(number)))
                continue;
            struct stat information
            {
            };
            if (::fstatat(descriptors.Value, std::to_string(number).c_str(), &information, 0) == 0)
            {
                if (Target(information))
                    ++Report.DescriptorReferences;
            }
            else if (errno != ENOENT && errno != ESRCH)
                Report.Retain("ProcessDescriptorIdentityUnavailable");
        }
    }
    std::map<pid_t, std::uint64_t> Identities(int root)
    {
        std::map<pid_t, std::uint64_t> result;
        for (auto pid : Numbers(root))
        {
            if (!Budget())
                break;
            Descriptor process(
                ::openat(root, std::to_string(pid).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
            if (process.Value < 0)
            {
                if (errno != ENOENT && errno != ESRCH)
                    Report.Retain("ProcessIdentityUnavailable");
                continue;
            }
            try
            {
                result.emplace(pid, GuestLinux::ServiceIdentity::ParseStat(
                                        GuestLinux::ServiceIdentity::ReadAt(process.Value, "stat", 65536), pid)
                                        .StartTicks);
            }
            catch (...)
            {
                Report.Retain("ProcessIdentityChangedDuringCensus");
            }
        }
        return result;
    }

  public:
    GpuReferenceCensus(std::set<GpuFileIdentity> files, std::set<int> ownInspectionPins)
        : Files(std::move(files)), OwnPins(std::move(ownInspectionPins))
    {
        if (Files.empty() || Files.size() > 65536 || OwnPins.size() > 65536)
            throw std::runtime_error("A bounded exact GPU file identity set is required");
    }
    GpuReferenceReport Collect()
    {
        if (::geteuid())
            throw std::runtime_error("GPU reference observation requires guest root");
        struct __user_cap_header_struct header
        {
        };
        struct __user_cap_data_struct capabilities[2]{};
        header.version = _LINUX_CAPABILITY_VERSION_3;
        if (::syscall(SYS_capget, &header, capabilities) ||
            !(capabilities[CAP_SYS_PTRACE / 32].effective & (1u << (CAP_SYS_PTRACE % 32))))
        {
            Report.Retain("CompleteProcessVisibilityRequiresSysPtraceCapability");
            return Report;
        }
        Descriptor root(::open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (root.Value < 0)
        {
            Report.Retain("ProcUnavailable");
            return Report;
        }
        return CollectAt(root.Value);
    }

  private:
    // Synthetic /proc fixture seam, unavailable to production callers. The
    // public collection path always checks root/capability and uses /proc.
    GpuReferenceReport CollectAt(int procRoot)
    {
        try
        {
            auto before = Identities(procRoot);
            for (auto const &[pid, start] : before)
            {
                if (!Budget())
                    break;
                Descriptor process(
                    ::openat(procRoot, std::to_string(pid).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
                if (process.Value < 0)
                {
                    Report.Retain("ProcessSetChangedDuringCensus");
                    continue;
                }
                auto observed = GuestLinux::ServiceIdentity::ParseStat(
                    GuestLinux::ServiceIdentity::ReadAt(process.Value, "stat", 65536), pid);
                if (observed.StartTicks != start)
                {
                    Report.Retain("ProcessIdentityChangedDuringCensus");
                    continue;
                }
                ++Report.Processes;
                Maps(process.Value);
                Descriptor tasks(::openat(process.Value, "task", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
                if (tasks.Value < 0)
                {
                    Report.Retain("ProcessTaskInventoryUnavailable");
                    continue;
                }
                auto taskIds = Numbers(tasks.Value);
                for (auto tid : taskIds)
                {
                    Descriptor task(::openat(tasks.Value, std::to_string(tid).c_str(),
                                             O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
                    if (task.Value < 0)
                    {
                        Report.Retain("ProcessTaskSetChangedDuringCensus");
                        continue;
                    }
                    Task(task.Value, tid, pid);
                }
                if (taskIds != Numbers(tasks.Value))
                    Report.Retain("ProcessTaskSetChangedDuringCensus");
                auto after = GuestLinux::ServiceIdentity::ParseStat(
                    GuestLinux::ServiceIdentity::ReadAt(process.Value, "stat", 65536), pid);
                if (after.StartTicks != start)
                    Report.Retain("ProcessIdentityChangedDuringCensus");
            }
            if (before != Identities(procRoot))
                Report.Retain("ProcessSetChangedDuringCensus");
        }
        catch (...)
        {
            Report.Retain("ReferenceCensusIncomplete");
        }
        return Report;
    }
};
} // namespace NanaBox::GpuDeployment
#endif
