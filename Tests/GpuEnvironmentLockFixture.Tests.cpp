#include "GuestLinuxGpuPackage.h"
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace NanaBox::GpuDeployment
{
struct LinuxProjectionTestAccess
{
    using Store = LinuxPackageStore;
    using Fd = Store::Fd;
    static std::unique_ptr<Store> Create(int root, int packages)
    {
        return std::unique_ptr<Store>(new Store(Fd(::fcntl(root, F_DUPFD_CLOEXEC, 3)),
                                                 Fd(::fcntl(packages, F_DUPFD_CLOEXEC, 3))));
    }
    static nlohmann::json Rollback(Store &store) { return store.Rollback(); }
};
}

namespace
{
namespace Fs = std::filesystem;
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
void Write(Fs::path const &path, std::string const &value)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
    if (!output)
        throw std::runtime_error("fixture write failed");
    output.close();
    if (!output || ::chmod(path.c_str(), 0600))
        throw std::runtime_error("fixture close or chmod failed");
}
void TestInterruptedRollbackRetainsReversedJournal()
{
    char pattern[] = "/tmp/nanabox-gpu-rollback.XXXXXX";
    auto created = ::mkdtemp(pattern);
    if (!created)
        throw std::runtime_error("could not create rollback fixture");
    Fs::path root(created), packages = root / "packages", package = packages / "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    if (::chmod(root.c_str(), 0700) || !Fs::create_directories(package) || ::chmod(packages.c_str(), 0700) ||
        ::chmod(package.c_str(), 0700))
        throw std::runtime_error("could not prepare rollback directories");
    Write(root / "active.json", "{\"Version\":1,\"PackageId\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}\n");
    Write(root / "journal.json",
          "{\"Version\":1,\"OldId\":\"\",\"NewId\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\","
          "\"Phase\":\"Prepared\"}\n");
    Write(package / "projection.json",
          "{\"Version\":1,\"PackageId\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"Entries\":[]}\n");
    Write(package / "retained-payload", "package bytes remain available\n");
    auto receiptBefore = std::ifstream(package / "projection.json", std::ios::binary);
    std::string receipt(std::istreambuf_iterator<char>(receiptBefore), {});
    int rootFd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    int packagesFd = ::open(packages.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (rootFd < 0 || packagesFd < 0)
        throw std::runtime_error("could not pin rollback fixture directories");
    std::unique_ptr<NanaBox::GpuDeployment::LinuxPackageStore> store;
    try
    {
        store = NanaBox::GpuDeployment::LinuxProjectionTestAccess::Create(rootFd, packagesFd);
        bool stoppedAtFixtureLock = false;
        try
        {
            (void)NanaBox::GpuDeployment::LinuxProjectionTestAccess::Rollback(*store);
        }
        catch (std::exception const &error)
        {
            stoppedAtFixtureLock = std::string(error.what()).find("lock directory is unprotected") != std::string::npos;
        }
        Check(stoppedAtFixtureLock, "rollback reaches the deliberately unprotected temp lock fixture and stops before environment paths");
        auto journal = nlohmann::json::parse([&] {
            std::ifstream input(root / "journal.json", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(input), {});
        }());
        Check(journal.at("OldId") == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" && journal.at("NewId") == "" &&
                  journal.at("Rollback") == true,
              "interrupted rollback durably reverses the journal to its recoverable prior generation");
        Check(nlohmann::json::parse([&] {
                  std::ifstream input(root / "active.json", std::ios::binary);
                  return std::string(std::istreambuf_iterator<char>(input), {});
              }()).at("PackageId") == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
              "interrupted rollback preserves the currently registered generation for explicit recovery");
        std::ifstream receiptAfterFile(package / "projection.json", std::ios::binary);
        Check(std::string(std::istreambuf_iterator<char>(receiptAfterFile), {}) == receipt &&
                  Fs::exists(package / "retained-payload"),
              "interrupted rollback retains projection ownership receipt and package payload");
    }
    catch (...)
    {
        for (auto fd : {packagesFd, rootFd})
            if (fd >= 0)
                ::close(fd);
        store.reset();
        std::error_code cleanup;
        Fs::remove_all(root, cleanup);
        throw;
    }
    store.reset();
    for (auto fd : {packagesFd, rootFd})
        ::close(fd);
    std::error_code cleanup;
    Fs::remove_all(root, cleanup);
    if (cleanup)
        throw std::runtime_error("rollback fixture cleanup failed");
}
}

int main()
{
    char pattern[] = "/tmp/nanabox-gpu-environment-lock.XXXXXX";
    auto created = ::mkdtemp(pattern);
    if (!created)
    {
        std::cerr << "UNCAUGHT: could not create environment-lock fixture\n";
        return 1;
    }
    Fs::path root(created), run = root / "run", lock = run / "nanabox-gpu-environment.lock";
    int result = 0;
    try
    {
        if (::chmod(root.c_str(), 0700) || !Fs::create_directory(run) || ::chmod(run.c_str(), 0755) ||
            ::setenv("NANABOX_ENVLOCK_TEST_RUN", run.c_str(), 1))
            throw std::runtime_error("could not prepare the private lock fixture");

        {
            NanaBox::GpuDeployment::EnvironmentLock first;
            struct stat metadata{};
            Check(!::lstat(lock.c_str(), &metadata) && S_ISREG(metadata.st_mode) && metadata.st_uid == 0 &&
                      metadata.st_nlink == 1 && !(metadata.st_mode & 0077),
                  "production helper creates a private root-owned fixture lock file");
            bool rejected = false;
            try
            {
                NanaBox::GpuDeployment::EnvironmentLock second;
            }
            catch (std::exception const &error)
            {
                rejected = std::string(error.what()).find("registration is busy") != std::string::npos;
            }
            Check(rejected, "a competing production helper acquisition fails closed while the fixture lock is held");
        }

        {
            NanaBox::GpuDeployment::EnvironmentLock released;
            Check(true, "production helper reacquires the fixture lock after its previous owner releases it");
        }

        char blockedPattern[] = "/tmp/nanabox-gpu-environment-lock-blocked.XXXXXX";
        auto blockedCreated = ::mkdtemp(blockedPattern);
        if (!blockedCreated)
            throw std::runtime_error("could not create blocked lock fixture");
        Fs::path blockedRoot(blockedCreated), blockedRun = blockedRoot / "run";
        if (::chmod(blockedRoot.c_str(), 0700) || !Fs::create_directory(blockedRun) ||
            ::chmod(blockedRun.c_str(), 0777) || ::setenv("NANABOX_ENVLOCK_TEST_RUN", blockedRun.c_str(), 1))
            throw std::runtime_error("could not prepare blocked lock fixture");
        TestInterruptedRollbackRetainsReversedJournal();
        std::error_code blockedCleanup;
        Fs::remove_all(blockedRoot, blockedCleanup);
        if (blockedCleanup)
            throw std::runtime_error("blocked lock fixture cleanup failed");
    }
    catch (std::exception const &error)
    {
        ++Failures;
        std::cerr << "UNCAUGHT: " << error.what() << '\n';
    }
    std::error_code cleanup;
    Fs::remove_all(root, cleanup);
    if (cleanup)
    {
        ++Failures;
        std::cerr << "UNCAUGHT: fixture cleanup failed\n";
    }
    std::cout << "Production GPU environment lock fixture: " << Checks << " checks, " << Failures << " failures\n";
    return result || Failures ? 1 : 0;
}
