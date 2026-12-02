#include "GuestLinuxGpuMaintenance.h"
#include <openssl/evp.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

namespace NanaBox::GpuDeployment
{
struct LinuxPackageMaintenanceTestAccess
{
    using Json = nlohmann::json;
    using Observer = std::function<GpuReferenceReport(std::set<GpuFileIdentity>, std::set<int>)>;
    static std::string ControlRevision(int root) { return LinuxPackageMaintenance::Revision(root); }
    static Json CensusAt(int packages, std::string const &id, std::string const &revision, unsigned budget,
                         Observer const &observe)
    {
        return LinuxPackageMaintenance::CensusAt(packages, id, revision, budget, observe);
    }
};
}

namespace
{
namespace Fs = std::filesystem;
using Json = nlohmann::json;
constexpr char PackageId[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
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
template <class F> bool Rejects(F &&action)
{
    try
    {
        action();
        return false;
    }
    catch (...)
    {
        return true;
    }
}
void MakeDirectory(Fs::path const &path)
{
    Fs::create_directories(path);
    if (::chmod(path.c_str(), 0700))
        throw std::runtime_error("fixture directory chmod failed");
}
std::string Read(Fs::path const &path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}
void Write(Fs::path const &path, std::string const &value)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
    if (!output)
        throw std::runtime_error("fixture write failed");
    output.close();
    if (::chmod(path.c_str(), 0600))
        throw std::runtime_error("fixture file chmod failed");
}
std::string Digest(std::string const &value)
{
    unsigned char bytes[32]{};
    unsigned length = 0;
    if (::EVP_Digest(value.data(), value.size(), bytes, &length, ::EVP_sha256(), nullptr) != 1 || length != 32)
        throw std::runtime_error("fixture SHA failed");
    std::string result;
    for (auto byte : bytes)
    {
        result += "0123456789abcdef"[byte >> 4];
        result += "0123456789abcdef"[byte & 15];
    }
    return result;
}
std::string Elf()
{
    struct utsname machine{};
    if (::uname(&machine))
        throw std::runtime_error("uname failed");
    std::string value(64, '\0');
    value[0] = '\x7f';
    value[1] = 'E';
    value[2] = 'L';
    value[3] = 'F';
    value[4] = 2;
    value[5] = 1;
    value[6] = 1;
    unsigned code = std::string(machine.machine) == "aarch64" ? 183 : 62;
    value[18] = static_cast<char>(code & 0xff);
    value[19] = static_cast<char>(code >> 8);
    return value;
}
struct Fixture
{
    char Name[64] = "/tmp/nanabox-gpu-census.XXXXXX";
    Fs::path Base, Packages, Package, File, Manifest, Active, Projection, Foreign;
    int RootFd = -1, PackagesFd = -1;
    std::string Content = Elf();
    Json ManifestValue;
    std::string Revision;
    Fixture()
    {
        auto path = ::mkdtemp(Name);
        if (!path)
            throw std::runtime_error("mkdtemp failed");
        Base = path;
        if (::chmod(Base.c_str(), 0700))
            throw std::runtime_error("fixture root chmod failed");
        Packages = Base / "packages";
        Package = Packages / PackageId;
        MakeDirectory(Packages);
        MakeDirectory(Package);
        File = Package / "linux/drivers/vendor/driver.ko";
        MakeDirectory(File.parent_path());
        Write(File, Content);
        Manifest = Package / "gpu-package.json";
        Json files = Json::array({{{"Name", "linux/drivers/vendor/driver.ko"},
                                   {"Role", "LinuxDriver"},
                                   {"SHA256", Digest(Content)},
                                   {"Size", Content.size()}}});
        struct utsname machine{};
        if (::uname(&machine))
            throw std::runtime_error("uname failed");
        ManifestValue = {{"Version", 1},
                         {"TargetOs", "Linux"},
                         {"Architecture", std::string(machine.machine) == "aarch64" ? "arm64" : "amd64"},
                         {"PackageId", PackageId},
                         {"Files", files},
                         {"Drivers", Json::array()}};
        Write(Manifest, ManifestValue.dump() + "\n");
        Revision = Digest(ManifestValue.dump());
        Active = Base / "active.json";
        Projection = Package / "projection.json";
        Foreign = Package / "foreign.keep";
        Write(Active, "{\"Version\":1,\"PackageId\":\"" + std::string(PackageId) + "\"}\n");
        Write(Projection, "{\"Version\":1,\"PackageId\":\"" + std::string(PackageId) + "\",\"Entries\":[]}\n");
        Write(Foreign, "preserve this unrelated file\n");
        RootFd = ::open(Base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        PackagesFd = ::open(Packages.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (RootFd < 0 || PackagesFd < 0)
            throw std::runtime_error("open packages directory failed");
    }
    ~Fixture()
    {
        for (auto fd : {PackagesFd, RootFd})
            if (fd >= 0)
                ::close(fd);
        std::error_code error;
        Fs::remove_all(Base, error);
    }
};
void TestControlRevisionBindsActiveGenerationAndPendingState()
{
    Fixture fixture;
    auto revision = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::ControlRevision(fixture.RootFd);
    Write(fixture.Active, "{\"Version\":1,\"PackageId\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\"}\n");
    auto activeChanged = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::ControlRevision(fixture.RootFd);
    Check(activeChanged != revision, "control revision changes when the active package generation changes");
    Write(fixture.Base / "journal.json",
          "{\"Version\":1,\"OldId\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\","
          "\"NewId\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"Phase\":\"Prepared\"}\n");
    auto pendingChanged = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::ControlRevision(fixture.RootFd);
    Check(pendingChanged != activeChanged, "pending registration journal changes the control revision");
    Write(fixture.Base / "control-revision", "fixture-control-revision\n");
    auto controlChanged = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::ControlRevision(fixture.RootFd);
    Check(controlChanged != pendingChanged, "published control nonce changes the control revision");
}
void TestValidBusyObservationAndNoMutation()
{
    Fixture fixture;
    auto active = Read(fixture.Active), projection = Read(fixture.Projection), manifest = Read(fixture.Manifest),
         foreign = Read(fixture.Foreign), content = Read(fixture.File);
    struct stat expected{};
    if (::stat(fixture.File.c_str(), &expected))
        throw std::runtime_error("stat fixture driver failed");
    bool observerCalled = false, exactIdentity = false, pinsOpen = false;
    auto result = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
        fixture.PackagesFd, PackageId, fixture.Revision, 15000,
        [&](std::set<NanaBox::GpuDeployment::GpuFileIdentity> identities, std::set<int> pins) {
            observerCalled = true;
            exactIdentity = identities.size() == 1 &&
                            identities.count({static_cast<std::uint64_t>(expected.st_dev),
                                              static_cast<std::uint64_t>(expected.st_ino)}) == 1;
            pinsOpen = pins.size() == 1;
            for (auto pin : pins)
            {
                struct stat actual{};
                if (::fstat(pin, &actual) || actual.st_dev != expected.st_dev || actual.st_ino != expected.st_ino)
                    pinsOpen = false;
            }
            NanaBox::GpuDeployment::GpuReferenceReport report;
            report.Processes = 1;
            report.MappedReferences = 1;
            report.Retain("SyntheticIncompleteObservation");
            return report;
        });
    Check(observerCalled, "valid revision performs the injected production observer call");
    Check(exactIdentity, "observer receives the package file's exact device/inode identity");
    Check(pinsOpen, "observer receives a live pinned descriptor for the exact package file");
    Check(result.at("Success") == true && result.at("ReadOnly") == true, "Census reports successful read-only verification");
    Check(result.at("FileHashesVerified") == true && result.at("FilesVerified") == 1,
          "Census hash-verifies the exact manifest file before observing references");
    Check(result.at("GuestAbiCompatibilityVerified") == false && result.at("GpuWorkloadTested") == false,
          "Census does not claim ABI compatibility or GPU workload testing");
    auto observation = result.at("ReferenceObservation");
    Check(observation.at("CompleteForObservedPidNamespace") == false &&
              observation.at("MappedReferences") == 1 &&
              observation.at("IncompleteReasons").at(0) == "SyntheticIncompleteObservation",
          "busy/incomplete reference evidence is preserved in the typed response");
    Check(Read(fixture.Active) == active && Read(fixture.Projection) == projection &&
              Read(fixture.Manifest) == manifest && Read(fixture.Foreign) == foreign && Read(fixture.File) == content,
          "Census leaves active registration, projection receipt, manifest and package files unchanged");
}
void TestStaleRevisionAndBadHashFailBeforeObserver()
{
    {
        Fixture fixture;
        bool called = false;
        Check(Rejects([&] {
                  NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
                      fixture.PackagesFd, PackageId, std::string(64, '0'), 15000,
                      [&](auto, auto) {
                          called = true;
                          return NanaBox::GpuDeployment::GpuReferenceReport{};
                      });
              }),
              "stale manifest revision is rejected");
        Check(!called, "stale revision does not invoke the reference observer");
    }
    {
        Fixture fixture;
        auto altered = fixture.Content;
        altered.back() = 'X';
        Write(fixture.File, altered);
        bool called = false;
        Check(Rejects([&] {
                  NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
                      fixture.PackagesFd, PackageId, fixture.Revision, 15000,
                      [&](auto, auto) {
                          called = true;
                          return NanaBox::GpuDeployment::GpuReferenceReport{};
                      });
              }),
              "package bytes that no longer match the manifest are rejected");
        Check(!called, "hash failure does not invoke the reference observer");
    }
    {
        Fixture fixture;
        bool called = false;
        Check(Rejects([&] {
                  NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
                      fixture.PackagesFd, PackageId, fixture.Revision, 15000,
                      [&](auto, auto) {
                          called = true;
                          Write(fixture.Manifest, "{}\n");
                          return NanaBox::GpuDeployment::GpuReferenceReport{};
                      });
              }),
              "manifest revision change during reference observation fails closed");
        Check(called, "manifest race is detected after the injected reference observation");
    }
}
void TestBoundsAndIdentityValidation()
{
    Fixture fixture;
    auto noObserver = NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::Observer{};
    Check(Rejects([&] {
              NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
                  fixture.PackagesFd, PackageId, fixture.Revision, 0, noObserver);
          }),
          "zero budget or missing observer is rejected");
    bool called = false;
    Check(Rejects([&] {
              NanaBox::GpuDeployment::LinuxPackageMaintenanceTestAccess::CensusAt(
                  fixture.PackagesFd, "not-a-package", fixture.Revision, 15000,
                  [&](auto, auto) {
                      called = true;
                      return NanaBox::GpuDeployment::GpuReferenceReport{};
                  });
          }),
          "invalid selected package identity is rejected");
    Check(!called, "invalid selection never invokes the observer");
}
}
int main()
{
    try
    {
        TestControlRevisionBindsActiveGenerationAndPendingState();
        TestValidBusyObservationAndNoMutation();
        TestStaleRevisionAndBadHashFailBeforeObserver();
        TestBoundsAndIdentityValidation();
    }
    catch (std::exception const &error)
    {
        ++Failures;
        std::cerr << "UNCAUGHT: " << error.what() << '\n';
    }
    std::cout << "Production Linux GPU Census: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
