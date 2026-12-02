#include "GuestGpuReferenceCensus.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <cstdlib>
#include <cstdio>
#include <sys/sysmacros.h>

namespace NanaBox::GpuDeployment
{
struct GpuReferenceCensusTestAccess
{
    static GpuReferenceReport CollectAt(std::set<GpuFileIdentity> files, std::set<int> pins, int procRoot)
    {
        GpuReferenceCensus census(std::move(files), std::move(pins));
        return census.CollectAt(procRoot);
    }
};
}

namespace
{
    using namespace NanaBox::GpuDeployment;
    int Checks = 0, Failures = 0;
    void Check(bool value, char const *label)
    {
        ++Checks;
        if (!value)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }
    struct TempTree
    {
        std::filesystem::path Root;
        TempTree()
        {
            char pattern[] = "/tmp/nanabox-gpu-census-XXXXXX";
            auto path = ::mkdtemp(pattern);
            if (!path)
                throw std::runtime_error("mkdtemp failed");
            Root = path;
            std::filesystem::create_directories(Root / "proc");
            std::filesystem::create_directories(Root / "pkg");
        }
        ~TempTree()
        {
            std::error_code error;
            std::filesystem::remove_all(Root, error);
        }
    };
    void Write(std::filesystem::path const &path, std::string const &text)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file || !(file << text))
            throw std::runtime_error("fixture write failed");
        file.close();
        if (!file)
            throw std::runtime_error("fixture close failed");
    }
    std::string Stat(pid_t pid, std::uint64_t start)
    {
        std::ostringstream value;
        value << pid << " (synthetic-gpu-census) S";
        for (unsigned i = 0; i < 18; ++i)
            value << " 0";
        value << ' ' << start << '\n';
        return value.str();
    }
    std::string MapsLine(struct stat const &file)
    {
        std::ostringstream value;
        value << "00400000-00452000 r-xp 00000000 " << std::hex << major(file.st_dev) << ':' << minor(file.st_dev)
              << std::dec << ' ' << static_cast<std::uint64_t>(file.st_ino) << " /synthetic/package/driver.ko\n";
        return value.str();
    }
    struct ProcFixture
    {
        TempTree Tree;
        pid_t Pid = 0, Tid = 0;
        std::filesystem::path Process, Task, Target;
        int ProcFd = -1;
        struct stat TargetStat{};
        explicit ProcFixture(bool makeTask = true)
        {
            auto self = static_cast<pid_t>(::getpid());
            Pid = self < 1000000000 ? self + 1000000000 : self - 1000000000;
            Tid = Pid + 1;
            Target = Tree.Root / "pkg" / "driver.ko";
            Write(Target, "synthetic file backing identity");
            if (::stat(Target.c_str(), &TargetStat))
                throw std::runtime_error("fixture stat failed");
            Process = Tree.Root / "proc" / std::to_string(Pid);
            std::filesystem::create_directories(Process);
            Write(Process / "stat", Stat(Pid, 987654));
            Write(Process / "maps", MapsLine(TargetStat));
            if (makeTask)
            {
                Task = Process / "task" / std::to_string(Tid);
                std::filesystem::create_directories(Task / "fd");
                std::filesystem::create_symlink(Target, Task / "fd" / "7");
                std::filesystem::create_symlink(Target, Task / "exe");
            }
            ProcFd = ::open((Tree.Root / "proc").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            if (ProcFd < 0)
                throw std::runtime_error("fixture proc open failed");
        }
        ~ProcFixture()
        {
            if (ProcFd >= 0)
                ::close(ProcFd);
        }
        GpuFileIdentity Identity() const { return GpuFileIdentity::From(TargetStat); }
    };
    void TestExactMappedDescriptorAndExecutableReferences()
    {
        ProcFixture fixture;
        auto report = GpuReferenceCensusTestAccess::CollectAt({fixture.Identity()}, {}, fixture.ProcFd);
        Check(report.Complete, "synthetic process/task census completes");
        Check(report.MappedReferences == 1, "maps reference matches exact device/inode identity");
        Check(report.DescriptorReferences == 1, "open descriptor symlink matches exact device/inode identity");
        Check(report.DirectoryReferences == 1, "executable link reference matches exact device/inode identity");
        Check(!report.Unreferenced(), "any exact observed reference retains the file");

        auto otherDevice = fixture.Identity();
        ++otherDevice.Device;
        auto decoy = GpuReferenceCensusTestAccess::CollectAt({otherDevice}, {}, fixture.ProcFd);
        Check(decoy.Complete && decoy.Unreferenced(), "same inode on a different device does not match");
        Check(!decoy.MappedReferences && !decoy.DescriptorReferences && !decoy.DirectoryReferences,
              "nonmatching device/inode pair produces no reference counts");

        auto otherInode = fixture.Identity();
        ++otherInode.Inode;
        auto inodeDecoy = GpuReferenceCensusTestAccess::CollectAt({otherInode}, {}, fixture.ProcFd);
        Check(inodeDecoy.Complete && inodeDecoy.Unreferenced(), "same device with a different inode does not match");
    }
    void TestPidIdentityMismatchFailsClosed()
    {
        ProcFixture fixture;
        Write(fixture.Process / "stat", Stat(fixture.Pid + 9, 987654));
        auto report = GpuReferenceCensusTestAccess::CollectAt({fixture.Identity()}, {}, fixture.ProcFd);
        Check(!report.Complete && !report.Unreferenced(), "PID/stat identity mismatch cannot prove unreferenced");
        Check(std::find(report.Reasons.begin(), report.Reasons.end(), "ProcessIdentityChangedDuringCensus") != report.Reasons.end(),
              "PID identity mismatch is recorded as incomplete evidence");
    }
    void TestTaskInventoryUnavailableFailsClosed()
    {
        ProcFixture fixture(false);
        Write(fixture.Process / "task", "not a directory");
        auto report = GpuReferenceCensusTestAccess::CollectAt({fixture.Identity()}, {}, fixture.ProcFd);
        Check(!report.Complete && !report.Unreferenced(), "unavailable task inventory cannot prove unreferenced");
        Check(std::find(report.Reasons.begin(), report.Reasons.end(), "ProcessTaskInventoryUnavailable") != report.Reasons.end(),
              "unavailable task inventory is explicitly reported");
    }
    void TestMissingMapsFailsClosed()
    {
        ProcFixture fixture;
        std::filesystem::remove(fixture.Process / "maps");
        auto report = GpuReferenceCensusTestAccess::CollectAt({fixture.Identity()}, {}, fixture.ProcFd);
        Check(!report.Complete && !report.Unreferenced(), "unreadable maps cannot prove unreferenced");
        Check(std::find(report.Reasons.begin(), report.Reasons.end(), "ReferenceCensusIncomplete") != report.Reasons.end(),
              "missing maps are reported as incomplete census");
    }
}

int main()
{
    TestExactMappedDescriptorAndExecutableReferences();
    TestPidIdentityMismatchFailsClosed();
    TestTaskInventoryUnavailableFailsClosed();
    TestMissingMapsFailsClosed();
    std::cout << "Production GPU reference census: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
